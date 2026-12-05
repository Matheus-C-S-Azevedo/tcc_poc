/*
 * Testes do cálculo elétrico (main/calculo.c) com sinais sintéticos, no computador.
 *
 * O simulador reproduz a aquisição real: 6 kHz por canal, corrente amostrada meia amostra depois
 * da tensão (leitura alternada do ADC), nível DC no pino, amostras arredondadas para mV inteiros
 * e, opcionalmente, atraso do sensor de tensão, harmônica de 3ª ordem e ruído.
 */

#include <math.h>
#include <stdio.h>

#include "unity.h"
#include "calculo.h"

#define FS        6000.0
#define F_REDE    60.0
#define K_V       577.6     /* V/V, calibração de 17/10/2026 */
#define K_I       8.98      /* A/V */
#define DC_V_MV   1400.0
#define DC_I_MV   1490.0

typedef struct {
    double v_rms;           /* tensão RMS da fundamental na rede, V */
    double i_rms;           /* corrente RMS na carga, A */
    double fi_graus;        /* atraso real da corrente em relação à tensão (carga) */
    double atraso_zmpt;     /* atraso do sensor de tensão, graus */
    double h3;              /* amplitude da 3ª harmônica da tensão, relativa à fundamental */
    double ruido_mv;        /* ruído uniforme ±ruido_mv em cada amostra */
    int inverter;           /* sensor de corrente montado no sentido inverso */
    double f_hz;            /* frequência real da rede (0 = 60 Hz) */
} sinal_t;

static uint32_t s_semente = 12345;
static double ruido(double amp)
{
    s_semente = s_semente * 1103515245u + 12345u;               /* LCG determinístico */
    return amp * (((s_semente >> 8) & 0xffff) / 32767.5 - 1.0);
}

static calc_config_t config_padrao(void)
{
    calc_config_t c = {.k_v = K_V, .k_i = K_I, .fs_hz = FS, .f_rede_hz = F_REDE,
                       .atraso_amostragem = 0.5, .fase_graus = 0};
    return c;
}

/* Alimenta `n` pares a partir da amostra `inicio`. */
static void alimentar(calc_t *c, const sinal_t *s, uint32_t inicio, uint32_t n)
{
    const double w = 2 * M_PI * (s->f_hz > 0 ? s->f_hz : F_REDE);
    const double a_v = s->v_rms * sqrt(2) / K_V * 1000.0;       /* amplitude no pino, mV */
    const double a_i = s->i_rms * sqrt(2) / K_I * 1000.0;
    const double rad = M_PI / 180.0;
    for (uint32_t k = inicio; k < inicio + n; k++) {
        double t = k / FS;
        double tv = t - s->atraso_zmpt * rad / w;               /* tensão chega atrasada pelo sensor */
        double ti = t + 0.5 / FS;                               /* corrente lida meia amostra depois */
        double v = DC_V_MV + a_v * (sin(w * tv) + s->h3 * sin(3 * w * tv));
        double i = DC_I_MV + (s->inverter ? -a_i : a_i) * sin(w * ti - s->fi_graus * rad);
        if (s->ruido_mv > 0) {
            v += ruido(s->ruido_mv);
            i += ruido(s->ruido_mv);
        }
        calc_amostra(c, (int32_t)lround(v), (int32_t)lround(i));
    }
}

/* Uma janela de 1 s depois de 0,1 s de aquecimento (descartado). */
static calc_resultado_t medir(const sinal_t *s, const calc_config_t *cfg)
{
    calc_t c;
    calc_resultado_t r;
    calc_iniciar(&c, cfg);
    alimentar(&c, s, 0, 600);
    calc_fechar_janela(&c, &r);
    alimentar(&c, s, 600, 6000);
    TEST_ASSERT_TRUE(calc_fechar_janela(&c, &r));
    TEST_ASSERT_EQUAL_UINT32(6000, r.n);
    return r;
}

#define ERRO_REL(med, ref) (fabs((med) - (ref)) / (ref))

/* 1. Senoide de 127 V com nível DC: o RMS sai certo e o DC não aparece */
void test_c1_tensao_127v(void)
{
    sinal_t s = {.v_rms = 127.0};
    calc_config_t cfg = config_padrao();
    calc_resultado_t r = medir(&s, &cfg);
    printf("    V = %.3f V (erro %.4f%%), DC no pino = %.1f mV\n", r.v_rms,
           100 * ERRO_REL(r.v_rms, 127.0), r.v_dc_mv);
    TEST_ASSERT_TRUE(ERRO_REL(r.v_rms, 127.0) < 0.001);
    TEST_ASSERT_DOUBLE_WITHIN(1.0, DC_V_MV, r.v_dc_mv);
}

/* 2. Carga resistiva: FP = 1,00 e P = V·I */
void test_c2_resistiva_fp_1(void)
{
    sinal_t s = {.v_rms = 127.0, .i_rms = 1.26};
    calc_config_t cfg = config_padrao();
    calc_resultado_t r = medir(&s, &cfg);
    printf("    V = %.2f V, I = %.4f A, P = %.2f W, S = %.2f VA, FP = %.5f\n",
           r.v_rms, r.i_rms, r.p_w, r.s_va, r.fp);
    TEST_ASSERT_TRUE(r.fp > 0.9999);
    TEST_ASSERT_TRUE(ERRO_REL(r.i_rms, 1.26) < 0.002);
    TEST_ASSERT_TRUE(ERRO_REL(r.p_w, 127.0 * 1.26) < 0.003);
}

/* 3. Corrente atrasada 60°: FP = 0,50 */
void test_c3_indutiva_60_graus(void)
{
    sinal_t s = {.v_rms = 127.0, .i_rms = 1.26, .fi_graus = 60};
    calc_config_t cfg = config_padrao();
    calc_resultado_t r = medir(&s, &cfg);
    printf("    FP = %.5f (esperado 0,5), P = %.2f W\n", r.fp, r.p_w);
    TEST_ASSERT_DOUBLE_WITHIN(0.002, 0.5, r.fp);
}

/* 4. Sinal nulo (só DC): tudo zero, sem divisão por zero */
void test_c4_sinal_nulo(void)
{
    sinal_t s = {0};
    calc_config_t cfg = config_padrao();
    calc_resultado_t r = medir(&s, &cfg);
    TEST_ASSERT_TRUE(isfinite(r.fp) && isfinite(r.v_rms) && isfinite(r.i_rms));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0, r.v_rms);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0, r.i_rms);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0, r.fp);
    calc_t c;
    calc_iniciar(&c, &cfg);
    TEST_ASSERT_FALSE(calc_fechar_janela(&c, &r)); /* janela vazia */
}

/* 5. Leitura alternada sem compensação: FP cai para cos(1,8°); com compensação volta a 1 */
void test_c5_atraso_da_leitura_alternada(void)
{
    sinal_t s = {.v_rms = 127.0, .i_rms = 1.26};
    calc_config_t sem = config_padrao();
    sem.atraso_amostragem = 0;
    calc_config_t com = config_padrao();
    double fp_sem = medir(&s, &sem).fp;
    double fp_com = medir(&s, &com).fp;
    printf("    FP sem compensação = %.5f (cos 1,8° = %.5f); com = %.5f\n",
           fp_sem, cos(1.8 * M_PI / 180), fp_com);
    TEST_ASSERT_DOUBLE_WITHIN(0.0002, cos(1.8 * M_PI / 180), fp_sem);
    TEST_ASSERT_TRUE(fp_com > 0.9999);
}

/* 6. Atraso do sensor de tensão (ZMPT101B) de 3° compensado por PhaseCorrection */
void test_c6_correcao_de_fase_do_sensor(void)
{
    sinal_t s = {.v_rms = 127.0, .i_rms = 1.26, .atraso_zmpt = 3.0};
    calc_config_t sem = config_padrao();
    calc_config_t com = config_padrao();
    com.fase_graus = 3.0;
    double fp_sem = medir(&s, &sem).fp;
    double fp_com = medir(&s, &com).fp;
    printf("    atraso de 3°: FP sem correção = %.5f, com PhaseCorrection = 3° -> %.5f\n", fp_sem, fp_com);
    TEST_ASSERT_DOUBLE_WITHIN(0.0003, cos(3.0 * M_PI / 180), fp_sem);
    TEST_ASSERT_TRUE(fp_com > 0.9999);

    /* Correção negativa (tensão adiantada 10°): exercita o atraso do canal de tensão */
    sinal_t adiantada = {.v_rms = 127.0, .i_rms = 1.26, .atraso_zmpt = -10.0};
    calc_config_t neg = config_padrao();
    neg.fase_graus = -10.0;
    double fp_neg = medir(&adiantada, &neg).fp;
    printf("    tensão adiantada 10°, PhaseCorrection = -10° -> FP = %.5f\n", fp_neg);
    TEST_ASSERT_TRUE(fp_neg > 0.9999);
}

/* 7. Ruído de ±3 mV e quantização em mV inteiros */
void test_c7_ruido_e_quantizacao(void)
{
    sinal_t s = {.v_rms = 127.0, .i_rms = 1.26, .ruido_mv = 3.0};
    calc_config_t cfg = config_padrao();
    calc_resultado_t r = medir(&s, &cfg);
    printf("    com ruído: V = %.3f V (%.3f%%), I = %.4f A (%.3f%%), FP = %.5f\n",
           r.v_rms, 100 * ERRO_REL(r.v_rms, 127.0), r.i_rms, 100 * ERRO_REL(r.i_rms, 1.26), r.fp);
    TEST_ASSERT_TRUE(ERRO_REL(r.v_rms, 127.0) < 0.002);
    TEST_ASSERT_TRUE(ERRO_REL(r.i_rms, 1.26) < 0.005);
    TEST_ASSERT_TRUE(r.fp > 0.999);
}

/* 8. Tensão com topo achatado (3ª harmônica de 5%, fator de crista ~1,35 como a rede medida em
 *    outubro): o RMS verdadeiro sai certo; uma estimativa por pico erraria ~5% */
void test_c8_rms_verdadeiro_com_distorcao(void)
{
    sinal_t s = {.v_rms = 127.0, .h3 = 0.05};
    calc_config_t cfg = config_padrao();
    calc_resultado_t r = medir(&s, &cfg);
    double esperado = 127.0 * sqrt(1 + s.h3 * s.h3);
    double pico = 127.0 * sqrt(2) * (1 - s.h3);              /* pico em 90° */
    double por_pico = pico / sqrt(2);
    printf("    RMS verdadeiro = %.3f V (esperado %.3f); fator de crista %.3f; "
           "estimativa por pico = %.2f V (%.1f%% de erro)\n", r.v_rms, esperado,
           pico / esperado, por_pico, 100 * ERRO_REL(por_pico, esperado));
    TEST_ASSERT_TRUE(ERRO_REL(r.v_rms, esperado) < 0.001);
}

/* 9. Linearidade da corrente: 0,1 A e 3,5 A (limite do ACS712-05B) */
void test_c9_faixa_de_corrente(void)
{
    calc_config_t cfg = config_padrao();
    double correntes[] = {0.1, 3.5};
    for (int k = 0; k < 2; k++) {
        sinal_t s = {.v_rms = 127.0, .i_rms = correntes[k]};
        calc_resultado_t r = medir(&s, &cfg);
        printf("    I = %.4f A (esperado %.1f, erro %.3f%%)\n", r.i_rms, correntes[k],
               100 * ERRO_REL(r.i_rms, correntes[k]));
        TEST_ASSERT_TRUE(ERRO_REL(r.i_rms, correntes[k]) < 0.01);
    }
}

/* 10. Sensor de corrente invertido (P < 0 na placa): k_i negativo devolve P > 0, sem mudar I */
void test_c10_sensor_de_corrente_invertido(void)
{
    sinal_t s = {.v_rms = 127.0, .i_rms = 1.09, .fi_graus = 22.5, .inverter = 1};
    calc_config_t cfg = config_padrao();
    calc_resultado_t sem = medir(&s, &cfg);
    cfg.k_i = -K_I;
    calc_resultado_t com = medir(&s, &cfg);
    printf("    invertido: P = %.2f W, FP = %.4f -> com k_i < 0: P = %.2f W, FP = %.4f, I = %.4f A\n",
           sem.p_w, sem.fp, com.p_w, com.fp, com.i_rms);
    TEST_ASSERT_TRUE(sem.p_w < 0);
    TEST_ASSERT_TRUE(com.p_w > 0);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, sem.i_rms, com.i_rms);
    TEST_ASSERT_DOUBLE_WITHIN(0.002, cos(22.5 * M_PI / 180), com.fp);
}

/* 11. Corrente de partida: ruído sem carga vira 0; uma carga pequena acima dela é medida */
void test_c11_corrente_de_partida(void)
{
    calc_config_t cfg = config_padrao();
    cfg.i_partida_a = 0.08;
    sinal_t ruido_so = {.v_rms = 127.0, .i_rms = 0.043};       /* piso de ruído medido na placa */
    calc_resultado_t r = medir(&ruido_so, &cfg);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0, r.i_rms);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0, r.p_w);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0, r.s_va);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0, r.fp);
    TEST_ASSERT_TRUE(ERRO_REL(r.v_rms, 127.0) < 0.001);      /* a tensão continua medida */
    sinal_t carga = {.v_rms = 127.0, .i_rms = 0.10};
    r = medir(&carga, &cfg);
    printf("    0,043 A -> I = %.3f A, S = %.2f VA; 0,10 A -> I = %.4f A, FP = %.4f\n",
           0.0, 0.0, r.i_rms, r.fp);
    TEST_ASSERT_TRUE(ERRO_REL(r.i_rms, 0.10) < 0.01);
    TEST_ASSERT_TRUE(r.fp > 0.999);
}

/* 12. Potência reativa e ângulo: carga indutiva de 30° e erro de fase do sensor visto como ângulo */
void test_c12_reativa_e_angulo(void)
{
    calc_config_t cfg = config_padrao();
    sinal_t ind = {.v_rms = 127.0, .i_rms = 1.0, .fi_graus = 30};
    calc_resultado_t r = medir(&ind, &cfg);
    printf("    indutiva 30°: Q = %.2f var (esperado %.2f), ângulo = %.3f°\n", r.q_var,
           127.0 * sin(30 * M_PI / 180), r.fi_graus);
    TEST_ASSERT_DOUBLE_WITHIN(0.05, 30.0, r.fi_graus);
    TEST_ASSERT_TRUE(ERRO_REL(r.q_var, 127.0 * 0.5) < 0.005);

    /* Resistiva, sensor de tensão atrasando 3°, sem correção: o ângulo mostra −3° (corrente parece
     * adiantada) e indica PhaseCorrection = −ângulo = +3° */
    sinal_t res = {.v_rms = 127.0, .i_rms = 0.197, .atraso_zmpt = 3};
    r = medir(&res, &cfg);
    printf("    resistiva com sensor atrasando 3°: ângulo = %.3f° -> PhaseCorrection = %.3f°\n",
           r.fi_graus, -r.fi_graus);
    TEST_ASSERT_DOUBLE_WITHIN(0.05, -3.0, r.fi_graus);
    cfg.fase_graus = -r.fi_graus;
    r = medir(&res, &cfg);
    TEST_ASSERT_DOUBLE_WITHIN(0.05, 0.0, r.fi_graus);
}

/* 13. Carga pequena (ferro de solda, 0,197 A) com o ruído do sensor de corrente da placa
 *     (0,061 A RMS nas amostras brutas; ~0,043 A depois da interpolação de meia amostra, que é o piso
 *     visto sem carga e sem correção de fase). Sem desconto, o ruído infla I e S e o FP de uma carga
 *     resistiva cai; com desconto, o FP volta a ~1 nos dois casos: corrente interpolada
 *     (PhaseCorrection = 0) e corrente bruta (tensão atrasada, como na placa com −22°). */
void test_c13_ruido_de_corrente_descontado(void)
{
    const double ruido_bruto = 0.061;
    const double amp_mv = ruido_bruto / K_I * 1000.0 * sqrt(3);        /* uniforme ±amp_mv */
    calc_config_t cfg = config_padrao();
    sinal_t vazio = {.v_rms = 127.0, .ruido_mv = amp_mv};
    double piso = medir(&vazio, &cfg).i_rms;
    TEST_ASSERT_DOUBLE_WITHIN(0.004, ruido_bruto / sqrt(2), piso);

    const double fases[] = {0, -22};
    for (int k = 0; k < 2; k++) {
        sinal_t s = {.v_rms = 127.0, .i_rms = 0.197, .ruido_mv = amp_mv, .atraso_zmpt = fases[k]};
        cfg = config_padrao();
        cfg.fase_graus = fases[k];
        calc_resultado_t sem = medir(&s, &cfg);
        cfg.i_ruido_a = ruido_bruto;
        calc_resultado_t com = medir(&s, &cfg);
        printf("    fase %.0f°: piso %.4f A; sem desconto I = %.4f A, FP = %.4f; com desconto "
               "I = %.4f A, FP = %.4f; ângulo %.2f°\n", fases[k], piso, sem.i_rms, sem.fp,
               com.i_rms, com.fp, com.fi_graus);
        TEST_ASSERT_TRUE(sem.fp < 0.985);
        TEST_ASSERT_TRUE(ERRO_REL(com.i_rms, 0.197) < 0.01);
        TEST_ASSERT_TRUE(com.fp > 0.995);
        TEST_ASSERT_DOUBLE_WITHIN(1.0, 0.0, com.fi_graus);
    }
}

/* 14. Janela sem número inteiro de ciclos (na placa: ADC a ~5994 Hz → 60,06 ciclos por janela).
 *     Q e o ângulo devem ficar estáveis de uma janela para a outra, com o DC dos sensores presente. */
void test_c14_q_estavel_sem_ciclos_inteiros(void)
{
    sinal_t s = {.v_rms = 127.0, .i_rms = 0.197, .f_hz = 60.06};
    calc_config_t cfg = config_padrao();
    calc_t c;
    calc_resultado_t r;
    calc_iniciar(&c, &cfg);
    alimentar(&c, &s, 0, 600);
    calc_fechar_janela(&c, &r);
    double min = 1e9, max = -1e9;
    for (uint32_t j = 0; j < 20; j++) {
        alimentar(&c, &s, 600 + j * 6000, 6000);
        calc_fechar_janela(&c, &r);
        min = fmin(min, r.fi_graus);
        max = fmax(max, r.fi_graus);
    }
    printf("    60,06 Hz, carga resistiva, 20 janelas: ângulo entre %.3f° e %.3f°\n", min, max);
    TEST_ASSERT_DOUBLE_WITHIN(0.3, 0.0, min);
    TEST_ASSERT_DOUBLE_WITHIN(0.3, 0.0, max);
}
