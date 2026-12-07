#include <inttypes.h>
#include "esp_log.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_psram.h"
#include "esp_heap_caps.h"
#include "esp_rom_sys.h"
#include "nvs_flash.h"
#include "esp_app_desc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "aas_core.h"
#include "aquisicao.h"
#include "historico.h"
#include "painel.h"
#include "diagnostico.h"
#include "opcua_server.h"
#include "tempo.h"
#include "reset_info.h"
#include "wifi.h"

#define TIMEOUT_WIFI_MS 30000

// Modelo AAS embutido no firmware (EMBED_TXTFILES em main/CMakeLists.txt)
extern const char aas_json_inicio[] asm("_binary_energy_meter_aas_json_start");
extern const char aas_json_fim[] asm("_binary_energy_meter_aas_json_end");

static const char *TAG = "tcc_poc";

// Confirma no boot que a configuração da placa (N16R8) foi aplicada
static void log_system_info(void)
{
    esp_chip_info_t chip;
    esp_chip_info(&chip);

    uint32_t flash_size = 0;
    esp_flash_get_size(NULL, &flash_size);

    ESP_LOGI(TAG, "%s rev v%d.%d, %d núcleos a %" PRIu32 " MHz",
             CONFIG_IDF_TARGET, chip.revision / 100, chip.revision % 100,
             chip.cores, esp_rom_get_cpu_ticks_per_us());
    ESP_LOGI(TAG, "Flash: %" PRIu32 " MB", flash_size / (1024 * 1024));
    ESP_LOGI(TAG, "PSRAM: %zu MB", esp_psram_get_size() / (1024 * 1024));
    ESP_LOGI(TAG, "Heap interno: %zu KB livres de %zu KB",
             heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024,
             heap_caps_get_total_size(MALLOC_CAP_INTERNAL) / 1024);
    ESP_LOGI(TAG, "Heap PSRAM:   %zu KB livres de %zu KB",
             heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024,
             heap_caps_get_total_size(MALLOC_CAP_SPIRAM) / 1024);
}

// Registra o heap em cada etapa do boot para medir o custo de cada camada
static void log_heap(const char *etapa)
{
    ESP_LOGI(TAG, "[%s] heap interno %zu KB (maior bloco %zu KB), PSRAM %zu KB livres",
             etapa,
             heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024,
             heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024,
             heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
}

static void iniciar_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
}

#if CONFIG_TCC_SERVIDOR_AAS
static aas_server_t *s_servidor;

// Sobe o servidor OPC UA (e o SNTP) quando o Wi-Fi conecta. Em campo, depois de uma queda de
// energia, o roteador costuma voltar depois da placa: a medição e o SD não podem esperar a rede.
static void iniciar_rede_se_conectou(aas_model_t *model)
{
    static bool sntp_iniciado;
    static int64_t ultima_tentativa_us = INT64_MIN / 2;
    esp_ip4_addr_t ip;
    if (s_servidor || !wifi_conectado(&ip)) {
        return;
    }
    if (!sntp_iniciado) {
        tempo_iniciar();
        sntp_iniciado = true;
    }
    if (esp_timer_get_time() - ultima_tentativa_us < 30 * 1000000LL) {
        return;
    }
    ultima_tentativa_us = esp_timer_get_time();

    char host[16];
    snprintf(host, sizeof(host), IPSTR, IP2STR(&ip));
    aas_server_config_t cfg = AAS_SERVER_CONFIG_DEFAULT();
    cfg.port = CONFIG_TCC_OPCUA_PORT;
    cfg.endpoint_host = host;
    cfg.application_name = "TCC PoC - AAS embarcado";
    cfg.application_uri = "urn:tcc:poc";
    int64_t t0 = esp_timer_get_time();
    esp_err_t err = aas_server_start(model, &cfg, &s_servidor);
    if (err != ESP_OK) {
        s_servidor = NULL;
        ESP_LOGE(TAG, "Falha ao iniciar o servidor OPC UA (%s): nova tentativa em 30 s",
                 esp_err_to_name(err));
        return;
    }
    ESP_LOGI(TAG, "Servidor AAS no ar em %lld ms (%lld s após o boot)",
             (esp_timer_get_time() - t0) / 1000, esp_timer_get_time() / 1000000);
    log_heap("opcua");
    diagnostico_definir_servidor(s_servidor);
}

// Estado de operação: o pior entre sensores, rede e cartão
static void atualizar_estado(void)
{
    static const char *anterior;
    const char *nome;
    painel_estado_t painel;
    if (!aquisicao_sinal_ok()) {
        nome = "NoSignal", painel = PAINEL_SEM_SINAL;
    } else if (!wifi_conectado(NULL) || s_servidor == NULL) {
        nome = "NoWiFi", painel = PAINEL_SEM_WIFI;
    } else if (!historico_ok()) {
        nome = "SDError", painel = PAINEL_ERRO_SD;
    } else {
        nome = "Running", painel = PAINEL_OK;
    }
    painel_estado(painel);
    if (nome != anterior) {
        ESP_LOGI(TAG, "Estado: %s", nome);
        diagnostico_estado(nome);
        anterior = nome;
    }
}

// Ordem de boot pensada para campo: modelo, histórico e aquisição primeiro (não dependem da rede);
// Wi-Fi em segundo plano; servidor OPC UA quando a rede aparecer.
static void iniciar_aas(void)
{
    aas_model_t *model;
    // EMBED_TXTFILES acrescenta um '\0' ao final: não faz parte do JSON
    size_t tamanho = (size_t)(aas_json_fim - aas_json_inicio) - 1;
    int64_t t0 = esp_timer_get_time();
    esp_err_t err = aas_model_load_json(aas_json_inicio, tamanho, &model);
    int64_t t_carga = esp_timer_get_time() - t0;
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Falha ao carregar o modelo AAS: %s", esp_err_to_name(err));
        return;
    }
    aas_model_stats_t st;
    aas_model_get_stats(model, &st);
    ESP_LOGI(TAG, "Modelo AAS: JSON de %zu bytes carregado em %lld us; modelo ocupa %zu bytes",
             tamanho, t_carga, st.bytes);
    log_heap("aas");

    aas_set_string(model, "Identification/FirmwareVersion", esp_app_get_description()->version);
    ESP_ERROR_CHECK(diagnostico_iniciar(model, NULL));
    err = historico_iniciar(model); /* falha não é fatal: segue medindo, sem histórico */
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Histórico no SD desativado: %s", esp_err_to_name(err));
    }
    ESP_ERROR_CHECK(aquisicao_iniciar(model));
    ESP_LOGI(TAG, "Medindo %lld ms após o boot, antes da rede", esp_timer_get_time() / 1000);

    err = wifi_iniciar();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi não iniciado (%s): só medição e histórico", esp_err_to_name(err));
    }
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        iniciar_rede_se_conectou(model);
        atualizar_estado();
        diagnostico_atualizar();
        aquisicao_salvar_energia();
    }
}
#endif

void app_main(void)
{
    ESP_LOGI(TAG, "esp_aas_core v%s", aas_core_version());
    ESP_LOGI(TAG, "Motivo do último reset: %s", reset_info_motivo());
    if (reset_info_foi_brownout()) {
        ESP_LOGW(TAG, "Reinício por queda de tensão (brownout): verifique a fonte de 5 V");
    }
    log_system_info();
    log_heap("boot");

    iniciar_nvs();

#if CONFIG_TCC_SERVIDOR_MINIMO
    // Servidor mínimo da prova de viabilidade (comparação de memória): fluxo original
    esp_ip4_addr_t ip;
    esp_err_t err = wifi_conectar(TIMEOUT_WIFI_MS, &ip);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Sem Wi-Fi (%s); servidor OPC UA não iniciado", esp_err_to_name(err));
        return;
    }
    log_heap("wifi");
    tempo_iniciar();
    opcua_server_iniciar(&ip);
#else
    painel_iniciar(aquisicao_zerar_energia);
    iniciar_aas();
#endif
}
