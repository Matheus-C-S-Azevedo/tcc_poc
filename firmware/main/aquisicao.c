#include "aquisicao.h"

#include <math.h>
#include <string.h>
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_continuous.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "calculo.h"
#include "diagnostico.h"
#include "historico.h"
#include "tempo.h"

static const char *TAG = "aquisicao";

#define GPIO_TENSAO        4          /* ZMPT101B, após o divisor (ADC1 canal 3) */
#define GPIO_CORRENTE      5          /* ACS712, após o divisor (ADC1 canal 4) */
#define FS_TOTAL_HZ        12000      /* leitura alternada: 6 kHz por canal */
#define FS_CANAL_HZ        (FS_TOTAL_HZ / 2)
#define F_REDE_HZ          60
#define PARES_POR_JANELA   FS_CANAL_HZ            /* 1 s = 60 ciclos inteiros */
#define RESULTADOS_QUADRO  256                    /* ~21 ms por leitura do DMA */
#define BYTES_QUADRO       (RESULTADOS_QUADRO * SOC_ADC_DIGI_RESULT_BYTES)
#define BYTES_POOL         (BYTES_QUADRO * 8)     /* ~170 ms de folga no driver */

/* Constantes desta placa, medidas no ensaio de 05/12/2026 (registro D11/D12) */
#define POLARIDADE_I       (-1)       /* ACS712 montado no sentido inverso: P saía negativo */
#define I_RUIDO_A          0.061      /* ruído RMS bruto do canal de corrente: 0,043 A medidos sem carga com
                                       * a corrente interpolada em meia amostra (atenuação de √2) */
#define I_PARTIDA_A        0.08       /* corrente de partida (~10 VA em 127 V) */
/* Nível DC esperado nos pinos (~1,5 V = metade da alimentação × divisor 0,6). Fora desta faixa os
 * sensores estão sem alimentação (placa só no USB) ou ligando: a janela é descartada. */
#define DC_MIN_MV          1250
#define DC_MAX_MV          1750
/* Faixa plausível de cada amostra no pino. Com 127 V a tensão oscila ±0,33 V em torno de ~1,5 V, e a
 * corrente de 5 A de pico (limite do ACS712-05B) dá ±0,56 V. Amostras fora de 0,7–2,3 V só aparecem
 * com a alimentação dos sensores caindo ou subindo (o DC médio da janela pode ainda parecer normal)
 * ou acima da faixa do sensor: a janela é descartada se tiver mais de 0,5% delas (~5 ms). */
#define AMOSTRA_MIN_MV     700
#define AMOSTRA_MAX_MV     2300
#define FORA_MAX           (PARES_POR_JANELA / 200)

#define PILHA_TASK         4096
#define PRIORIDADE_TASK    10
#define NUCLEO_TASK        1

#define CAL "TechnicalData/Calibration/"
#define MED "OperationalData/Measurements/"
#define DIAG "OperationalData/Diagnostics/"

static aas_model_t *s_model;
static adc_continuous_handle_t s_adc;
static adc_cali_handle_t s_cali_v, s_cali_i;
static adc_channel_t s_canal_v, s_canal_i;
static volatile uint32_t s_overflows;

static struct {
    aas_prop_t *v, *i, *p, *s, *fp, *energia, *ultima, *tempo_proc, *overflows;
} p;

/* Buffers estáticos: fora da pilha da task */
static uint8_t s_bruto[BYTES_QUADRO];
static adc_continuous_data_t s_dados[RESULTADOS_QUADRO];

static bool IRAM_ATTR ao_transbordar(adc_continuous_handle_t h, const adc_continuous_evt_data_t *e, void *u)
{
    s_overflows++; /* o pool do driver encheu: amostras perdidas */
    return false;
}

static double arred(double x, double passo)
{
    return round(x / passo) * passo;
}

static void publicar(const calc_resultado_t *r, double energia_wh, int64_t tempo_proc_us)
{
    char iso[24];
    bool hora_ok = tempo_sincronizado();
    if (hora_ok) {
        tempo_iso_agora(iso, sizeof(iso));
    }
    aas_model_lock(s_model); /* o cliente vê V, I, P e FP da mesma janela */
    aas_prop_set_double(p.v, arred(r->v_rms, 0.01));
    aas_prop_set_double(p.i, arred(r->i_rms, 0.001));
    aas_prop_set_double(p.p, arred(r->p_w, 0.01));
    aas_prop_set_double(p.s, arred(r->s_va, 0.01));
    aas_prop_set_double(p.fp, arred(r->fp, 0.001));
    aas_prop_set_double(p.energia, arred(energia_wh, 0.0001));
    if (hora_ok) {
        aas_prop_set_string(p.ultima, iso);
    }
    aas_prop_set_int(p.tempo_proc, tempo_proc_us);
    aas_prop_set_int(p.overflows, s_overflows);
    aas_model_unlock(s_model);
}

static bool dc_valido(double mv)
{
    return mv >= DC_MIN_MV && mv <= DC_MAX_MV;
}

static void tarefa_aquisicao(void *arg)
{
    calc_t *calc = arg;
    calc_resultado_t r;
    double energia_wh = 0;
    int32_t v_pendente = -1;
    uint32_t pares = 0;
    int64_t tempo_proc = 0;
    int64_t inicio_janela = esp_timer_get_time();
    bool sinal_ok = true;
    bool anterior_ok = false;   /* a 1ª janela depois do boot ou de uma falha também é descartada */
    uint32_t fora_da_faixa = 0;

    while (true) {
        uint32_t lidos = 0;
        esp_err_t err = adc_continuous_read(s_adc, s_bruto, BYTES_QUADRO, &lidos, 1000);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Leitura do ADC: %s", esp_err_to_name(err));
            continue;
        }
        int64_t t0 = esp_timer_get_time();
        uint32_t n = 0;
        adc_continuous_parse_data(s_adc, s_bruto, lidos, s_dados, &n);

        for (uint32_t k = 0; k < n; k++) {
            if (!s_dados[k].valid) {
                continue;
            }
            int mv = 0;
            if (s_dados[k].channel == s_canal_v) {
                adc_cali_raw_to_voltage(s_cali_v, (int)s_dados[k].raw_data, &mv);
                v_pendente = mv; /* se vierem duas tensões seguidas, fica a mais recente */
                continue;
            }
            if (s_dados[k].channel != s_canal_i || v_pendente < 0) {
                continue;
            }
            adc_cali_raw_to_voltage(s_cali_i, (int)s_dados[k].raw_data, &mv);
            if (v_pendente < AMOSTRA_MIN_MV || v_pendente > AMOSTRA_MAX_MV ||
                mv < AMOSTRA_MIN_MV || mv > AMOSTRA_MAX_MV) {
                fora_da_faixa++;
            }
            calc_amostra(calc, v_pendente, mv);
            v_pendente = -1;
            pares++;

            if (pares == PARES_POR_JANELA) {
                int64_t agora = esp_timer_get_time();
                tempo_proc += agora - t0;
                t0 = agora;
                double duracao_s = (agora - inicio_janela) / 1e6;
                calc_fechar_janela(calc, &r);
                /* Sinal na faixa nesta janela; e na anterior também, porque logo depois que a
                 * alimentação volta o ZMPT101B ainda está estabilizando (ensaio: 144 V numa janela
                 * que passou pelos outros critérios) */
                bool na_faixa = dc_valido(r.v_dc_mv) && dc_valido(r.i_dc_mv) &&
                                fora_da_faixa <= FORA_MAX;
                bool valida = na_faixa && anterior_ok;
                anterior_ok = na_faixa;
                if (!valida) {
                    ESP_LOGW(TAG, "Janela descartada: DC v/i=%.0f/%.0f mV, %" PRIu32 " amostras fora da "
                             "faixa%s", r.v_dc_mv, r.i_dc_mv, fora_da_faixa,
                             na_faixa ? " (sinal voltando: aguardando estabilizar)" : " (alimentação dos sensores?)");
                    double dc_v = r.v_dc_mv, dc_i = r.i_dc_mv;
                    memset(&r, 0, sizeof(r));          /* publica zero, não um valor espúrio */
                    r.v_dc_mv = dc_v;
                    r.i_dc_mv = dc_i;
                } else if (r.p_w > 0) {
                    energia_wh += r.p_w * (pares / (double)FS_CANAL_HZ) / 3600.0;
                }
                if (valida != sinal_ok) {
                    sinal_ok = valida;
                    diagnostico_estado(valida ? "Running" : "NoSignal");
                }
                publicar(&r, energia_wh, tempo_proc);
                historico_registro_t h = {
                    .hora = time(NULL), .hora_ok = tempo_sincronizado(), .valido = valida,
                    .uptime_s = (uint32_t)(agora / 1000000), .v_rms = r.v_rms, .i_rms = r.i_rms,
                    .p_w = r.p_w, .s_va = r.s_va, .fp = r.fp, .fi_graus = r.fi_graus,
                    .energia_wh = energia_wh,
                };
                historico_registrar(&h); /* não bloqueia: fila para a task do SD */
                ESP_LOGI(TAG, "V=%.2f V  I=%.3f A  P=%.2f W  S=%.2f VA  FP=%.3f  Q=%.2f var  fi=%.2f°  "
                         "DC v/i=%.0f/%.0f mV  fs=%.0f Hz  proc=%lld us  ovf=%" PRIu32,
                         r.v_rms, r.i_rms, r.p_w, r.s_va, r.fp, r.q_var, r.fi_graus, r.v_dc_mv,
                         r.i_dc_mv, pares / duracao_s, tempo_proc, s_overflows);
                pares = 0;
                fora_da_faixa = 0;
                tempo_proc = 0;
                inicio_janela = agora;
            }
        }
        tempo_proc += esp_timer_get_time() - t0;
    }
}

static esp_err_t criar_calibracao(adc_channel_t canal, adc_cali_handle_t *out)
{
    adc_cali_curve_fitting_config_t cfg = {
        .unit_id = ADC_UNIT_1, .chan = canal, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12,
    };
    return adc_cali_create_scheme_curve_fitting(&cfg, out);
}

static double ler_cal(const char *caminho, double padrao)
{
    double v;
    if (aas_get_double(s_model, caminho, &v) != ESP_OK) {
        ESP_LOGW(TAG, "%s ausente no modelo: usando %.3f", caminho, padrao);
        return padrao;
    }
    return v;
}

esp_err_t aquisicao_iniciar(aas_model_t *model)
{
    s_model = model;
    p.v = aas_prop_find(model, MED "VoltageRMS");
    p.i = aas_prop_find(model, MED "CurrentRMS");
    p.p = aas_prop_find(model, MED "ActivePower");
    p.s = aas_prop_find(model, MED "ApparentPower");
    p.fp = aas_prop_find(model, MED "PowerFactor");
    p.energia = aas_prop_find(model, MED "AccumulatedEnergy");
    p.ultima = aas_prop_find(model, MED "LastUpdate");
    p.tempo_proc = aas_prop_find(model, DIAG "AcquisitionTime");
    p.overflows = aas_prop_find(model, DIAG "AdcOverflows");
    if (!p.v || !p.i || !p.p || !p.s || !p.fp || !p.energia || !p.ultima || !p.tempo_proc || !p.overflows) {
        ESP_LOGE(TAG, "Modelo sem as propriedades de medição esperadas");
        return ESP_ERR_NOT_FOUND;
    }

    static calc_t calc;
    calc_config_t cfg = {
        .k_v = ler_cal(CAL "VoltageFactor", 577.6),
        .k_i = POLARIDADE_I * ler_cal(CAL "CurrentFactor", 8.98),
        .fs_hz = FS_CANAL_HZ,
        .f_rede_hz = F_REDE_HZ,
        .atraso_amostragem = 0.5,
        /* PhaseCorrection no AAS = ângulo que a corrente parece atrasada em relação à tensão com uma
         * carga resistiva (o que a placa mede como fi sem correção). O cálculo recebe o atraso do canal
         * de tensão, que é o oposto. */
        .fase_graus = -ler_cal(CAL "PhaseCorrection", 0),
        .i_partida_a = I_PARTIDA_A,
        .i_ruido_a = I_RUIDO_A,
    };
    calc_iniciar(&calc, &cfg);
    ESP_LOGI(TAG, "Calibração do AAS: k_v=%.2f V/V, k_i=%.3f A/V, fase=%.2f°", cfg.k_v, cfg.k_i, cfg.fase_graus);

    adc_unit_t unidade;
    ESP_ERROR_CHECK(adc_continuous_io_to_channel(GPIO_TENSAO, &unidade, &s_canal_v));
    ESP_ERROR_CHECK(adc_continuous_io_to_channel(GPIO_CORRENTE, &unidade, &s_canal_i));
    ESP_ERROR_CHECK(criar_calibracao(s_canal_v, &s_cali_v));
    ESP_ERROR_CHECK(criar_calibracao(s_canal_i, &s_cali_i));

    adc_continuous_handle_cfg_t hcfg = {.max_store_buf_size = BYTES_POOL, .conv_frame_size = BYTES_QUADRO};
    ESP_ERROR_CHECK(adc_continuous_new_handle(&hcfg, &s_adc));
    adc_digi_pattern_config_t padrao[2] = {
        {.atten = ADC_ATTEN_DB_12, .channel = s_canal_v, .unit = ADC_UNIT_1, .bit_width = ADC_BITWIDTH_12},
        {.atten = ADC_ATTEN_DB_12, .channel = s_canal_i, .unit = ADC_UNIT_1, .bit_width = ADC_BITWIDTH_12},
    };
    adc_continuous_config_t acfg = {
        .pattern_num = 2,
        .adc_pattern = padrao,
        .sample_freq_hz = FS_TOTAL_HZ,
        .conv_mode = ADC_CONV_SINGLE_UNIT_1,
    };
    ESP_ERROR_CHECK(adc_continuous_config(s_adc, &acfg));
    adc_continuous_evt_cbs_t cbs = {.on_pool_ovf = ao_transbordar};
    ESP_ERROR_CHECK(adc_continuous_register_event_callbacks(s_adc, &cbs, NULL));
    ESP_ERROR_CHECK(adc_continuous_start(s_adc));

    if (xTaskCreatePinnedToCore(tarefa_aquisicao, "aquisicao", PILHA_TASK, &calc, PRIORIDADE_TASK,
                                NULL, NUCLEO_TASK) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "ADC1 canais %d (GPIO %d) e %d (GPIO %d) a %d Hz cada, núcleo %d",
             s_canal_v, GPIO_TENSAO, s_canal_i, GPIO_CORRENTE, FS_CANAL_HZ, NUCLEO_TASK);
    return ESP_OK;
}
