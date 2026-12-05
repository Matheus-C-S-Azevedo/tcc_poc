#include "diagnostico.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "reset_info.h"

static const char *TAG = "diagnostico";

static aas_model_t *s_model;
static aas_server_t *s_servidor;

static struct {
    aas_prop_t *estado, *reset, *uptime, *heap, *heap_min, *maior_bloco, *psram, *pilha_opcua, *rssi;
} p;

#define CAMINHO "OperationalData/Diagnostics/"

esp_err_t diagnostico_iniciar(aas_model_t *model, aas_server_t *servidor)
{
    s_model = model;
    s_servidor = servidor;
    p.estado = aas_prop_find(model, CAMINHO "OperatingState");
    p.reset = aas_prop_find(model, CAMINHO "ResetReason");
    p.uptime = aas_prop_find(model, CAMINHO "Uptime");
    p.heap = aas_prop_find(model, CAMINHO "FreeInternalHeap");
    p.heap_min = aas_prop_find(model, CAMINHO "MinFreeInternalHeap");
    p.maior_bloco = aas_prop_find(model, CAMINHO "LargestFreeInternalBlock");
    p.psram = aas_prop_find(model, CAMINHO "FreePSRAM");
    p.pilha_opcua = aas_prop_find(model, CAMINHO "OpcUaStackMinFree");
    p.rssi = aas_prop_find(model, CAMINHO "WiFiRSSI");
    if (!p.estado || !p.reset || !p.uptime || !p.heap || !p.heap_min || !p.maior_bloco ||
        !p.psram || !p.pilha_opcua || !p.rssi) {
        ESP_LOGE(TAG, "Modelo sem as propriedades esperadas em " CAMINHO);
        return ESP_ERR_NOT_FOUND;
    }
    aas_prop_set_string(p.reset, reset_info_motivo());
    diagnostico_atualizar();
    return ESP_OK;
}

void diagnostico_estado(const char *estado)
{
    if (p.estado) {
        aas_prop_set_string(p.estado, estado);
    }
}

void diagnostico_atualizar(void)
{
    if (s_model == NULL) {
        return;
    }
    wifi_ap_record_t ap;
    int rssi = (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) ? ap.rssi : 0;

    aas_model_lock(s_model); /* as métricas de um instante aparecem juntas para o cliente */
    aas_prop_set_int(p.uptime, esp_timer_get_time() / 1000000);
    aas_prop_set_int(p.heap, heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    aas_prop_set_int(p.heap_min, heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    aas_prop_set_int(p.maior_bloco, heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    aas_prop_set_int(p.psram, heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    aas_prop_set_int(p.pilha_opcua, s_servidor ? aas_server_stack_min_free(s_servidor) : 0);
    aas_prop_set_int(p.rssi, rssi);
    aas_model_unlock(s_model);
}

void diagnostico_definir_servidor(aas_server_t *servidor)
{
    s_servidor = servidor;
}
