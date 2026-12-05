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
// Carrega o modelo AAS, sobe o servidor OPC UA e mantém o diagnóstico atualizado
static void iniciar_aas(const esp_ip4_addr_t *ip)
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

    char host[16];
    snprintf(host, sizeof(host), IPSTR, IP2STR(ip));
    aas_server_config_t cfg = AAS_SERVER_CONFIG_DEFAULT();
    cfg.port = CONFIG_TCC_OPCUA_PORT;
    cfg.endpoint_host = host;
    cfg.application_name = "TCC PoC - AAS embarcado";
    cfg.application_uri = "urn:tcc:poc";

    aas_server_t *servidor;
    t0 = esp_timer_get_time();
    err = aas_server_start(model, &cfg, &servidor);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Falha ao iniciar o servidor OPC UA: %s", esp_err_to_name(err));
        return;
    }
    ESP_LOGI(TAG, "Servidor AAS no ar em %lld ms", (esp_timer_get_time() - t0) / 1000);
    log_heap("opcua");

    ESP_ERROR_CHECK(diagnostico_iniciar(model, servidor));
    err = historico_iniciar(model); /* falha não é fatal: segue medindo, sem histórico */
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Histórico no SD desativado: %s", esp_err_to_name(err));
    }
    ESP_ERROR_CHECK(aquisicao_iniciar(model));
    diagnostico_estado("Running");
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        diagnostico_atualizar();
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

    esp_ip4_addr_t ip;
    esp_err_t err = wifi_conectar(TIMEOUT_WIFI_MS, &ip);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Sem Wi-Fi (%s); servidor OPC UA não iniciado", esp_err_to_name(err));
        return;
    }
    log_heap("wifi");
    tempo_iniciar();

#if CONFIG_TCC_SERVIDOR_MINIMO
    opcua_server_iniciar(&ip);
#else
    iniciar_aas(&ip);
#endif
}
