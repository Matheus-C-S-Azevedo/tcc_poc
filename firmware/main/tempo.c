#include "tempo.h"

#include <sys/time.h>
#include <time.h>
#include "esp_log.h"
#include "esp_netif_sntp.h"

static const char *TAG = "tempo";
static volatile bool s_sincronizado;

static void ao_sincronizar(struct timeval *tv)
{
    s_sincronizado = true;
    char iso[24];
    tempo_iso_agora(iso, sizeof(iso));
    ESP_LOGI(TAG, "Horário sincronizado por SNTP: %s", iso);
}

void tempo_iniciar(void)
{
    // NTP.br (Brasil) e, como reserva, o pool mundial
    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(
        2, ESP_SNTP_SERVER_LIST("a.ntp.br", "pool.ntp.org"));
    cfg.sync_cb = ao_sincronizar;
    esp_err_t err = esp_netif_sntp_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Falha ao iniciar o SNTP: %s", esp_err_to_name(err));
    }
}

bool tempo_sincronizado(void)
{
    return s_sincronizado;
}

void tempo_iso_agora(char *buf, size_t tamanho)
{
    time_t agora = time(NULL);
    struct tm utc;
    gmtime_r(&agora, &utc);
    strftime(buf, tamanho, "%Y-%m-%dT%H:%M:%SZ", &utc);
}
