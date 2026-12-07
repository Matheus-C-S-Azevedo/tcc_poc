#include "historico.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"

static const char *TAG = "historico";

/* Pinagem: References/Projeto/pinagem.md (módulo com AMS1117 + 74LVC125, alimentado em 5 V) */
#define PINO_CS            39
#define PINO_SCK           40
#define PINO_MOSI          41
#define PINO_MISO          42
#define SPI_FREQ_KHZ       20000      /* verificado em 17/10/2026 */

#define PONTO_MONTAGEM     "/sdcard"
#define PASTA_LOG          PONTO_MONTAGEM "/log"
#define TAMANHO_FILA       16         /* ~16 s de folga se o cartão travar */
#define FSYNC_A_CADA       10         /* registros (≈ 10 s) */
#define REMONTAR_MS        10000

#define PILHA_TASK         6144
#define PRIORIDADE_TASK    3
#define NUCLEO_TASK        0

#define DIAG "OperationalData/Diagnostics/"

static QueueHandle_t s_fila;
static volatile uint32_t s_descartados_fila;   /* incrementado pela aquisição (núcleo 1) */
static aas_prop_t *s_p_gravados, *s_p_descartados;

static sdmmc_card_t *s_cartao;
static volatile bool s_montado;                /* lido pelo laço principal (estado e LEDs) */
static FILE *s_arq;
static char s_nome[48];
static uint32_t s_gravados, s_descartados_sd, s_desde_fsync;
static uint32_t s_boot_n;                      /* número do arquivo BOOTnnnn.CSV deste boot */
static int64_t s_ultima_tentativa_us = -REMONTAR_MS * 1000LL;

void historico_registrar(const historico_registro_t *r)
{
    if (s_fila == NULL || xQueueSend(s_fila, r, 0) != pdTRUE) {
        s_descartados_fila++;
    }
}

static void publicar_contadores(void)
{
    aas_prop_set_int(s_p_gravados, s_gravados);
    aas_prop_set_int(s_p_descartados, s_descartados_sd + s_descartados_fila);
}

static bool montar(void)
{
    s_ultima_tentativa_us = esp_timer_get_time();
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI2_HOST;
    host.max_freq_khz = SPI_FREQ_KHZ;
    sdspi_device_config_t disp = SDSPI_DEVICE_CONFIG_DEFAULT();
    disp.gpio_cs = PINO_CS;
    disp.host_id = SPI2_HOST;
    esp_vfs_fat_sdmmc_mount_config_t cfg = {
#if CONFIG_TCC_SD_FORMATAR
        .format_if_mount_failed = true,       /* só com a opção ligada: apaga um cartão sem FAT */
#endif
        .max_files = 2,
        .allocation_unit_size = 32 * 1024,
    };
    int64_t t0 = esp_timer_get_time();
    esp_err_t err = esp_vfs_fat_sdspi_mount(PONTO_MONTAGEM, &host, &disp, &cfg, &s_cartao);
    if (err != ESP_OK) {
        s_cartao = NULL;
        if (err == ESP_FAIL) {
            ESP_LOGW(TAG, "Cartão sem sistema de arquivos FAT (exFAT de fábrica?). "
                          "Formatar em FAT32 ou gravar com TCC_SD_FORMATAR");
        } else {
            ESP_LOGW(TAG, "Cartão SD indisponível (%s): sem cartão ou módulo sem alimentação; "
                          "nova tentativa em %d s", esp_err_to_name(err), REMONTAR_MS / 1000);
        }
        return false;
    }
    s_montado = true;
    ESP_LOGI(TAG, "Cartão montado em %lld ms: %s, %llu MB", (esp_timer_get_time() - t0) / 1000,
             s_cartao->cid.name,
             ((uint64_t)s_cartao->csd.capacity * s_cartao->csd.sector_size) / (1024 * 1024));
    if (mkdir(PASTA_LOG, 0775) != 0 && errno != EEXIST) {
        ESP_LOGW(TAG, "mkdir %s: errno %d", PASTA_LOG, errno);
    }
    return true;
}

static void fechar(void)
{
    if (s_arq) {
        fflush(s_arq);
        fsync(fileno(s_arq));
        fclose(s_arq);
        s_arq = NULL;
    }
}

static void desmontar(void)
{
    s_montado = false;
    if (s_arq) {
        fclose(s_arq); /* o cartão pode já ter sumido: sem fsync */
        s_arq = NULL;
    }
    if (s_cartao) {
        esp_vfs_fat_sdcard_unmount(PONTO_MONTAGEM, s_cartao);
        s_cartao = NULL;
    }
    s_nome[0] = '\0';
}

/* Primeiro BOOTnnnn.CSV livre: arquivos de antes do SNTP sincronizar ficam separados por boot */
static uint32_t proximo_boot(void)
{
    char nome[48];
    struct stat st;
    for (uint32_t n = 1; n < 10000; n++) {
        snprintf(nome, sizeof(nome), PASTA_LOG "/BOOT%04lu.CSV", (unsigned long)n);
        if (stat(nome, &st) != 0) {
            return n;
        }
    }
    return 9999;
}

static void nome_do_arquivo(const historico_registro_t *r, char *nome, size_t tamanho)
{
    if (r->hora_ok) {
        struct tm tm;
        gmtime_r(&r->hora, &tm); /* UTC, igual aos timestamps */
        snprintf(nome, tamanho, PASTA_LOG "/%04d%02d%02d.CSV", tm.tm_year + 1900, tm.tm_mon + 1,
                 tm.tm_mday);
    } else {
        if (s_boot_n == 0) {
            s_boot_n = proximo_boot();
        }
        snprintf(nome, tamanho, PASTA_LOG "/BOOT%04lu.CSV", (unsigned long)s_boot_n);
    }
}

static bool abrir(const char *nome)
{
    fechar();
    s_arq = fopen(nome, "a");
    if (s_arq == NULL) {
        ESP_LOGW(TAG, "fopen %s: errno %d", nome, errno);
        return false;
    }
    strlcpy(s_nome, nome, sizeof(s_nome));
    if (ftell(s_arq) == 0) {
        fputs("timestamp_utc,uptime_s,valido,v_rms,i_rms,p_w,s_va,fp,fi_graus,energia_wh\n", s_arq);
    }
    ESP_LOGI(TAG, "Gravando em %s", nome);
    return true;
}

static bool gravar(const historico_registro_t *r)
{
    char nome[48];
    nome_do_arquivo(r, nome, sizeof(nome));
    if (strcmp(nome, s_nome) != 0 && !abrir(nome)) { /* virada do dia ou SNTP sincronizou */
        return false;
    }
    char hora[24] = "";
    if (r->hora_ok) {
        struct tm tm;
        gmtime_r(&r->hora, &tm);
        strftime(hora, sizeof(hora), "%Y-%m-%dT%H:%M:%SZ", &tm);
    }
    int n = fprintf(s_arq, "%s,%lu,%d,%.2f,%.3f,%.2f,%.2f,%.3f,%.2f,%.4f\n", hora,
                    (unsigned long)r->uptime_s, r->valido ? 1 : 0, r->v_rms, r->i_rms, r->p_w,
                    r->s_va, r->fp, r->fi_graus, r->energia_wh);
    if (n < 0 || fflush(s_arq) != 0) {
        return false;
    }
    if (++s_desde_fsync >= FSYNC_A_CADA) {
        s_desde_fsync = 0;
        if (fsync(fileno(s_arq)) != 0) {
            return false;
        }
    }
    return true;
}

static void tarefa_historico(void *arg)
{
    historico_registro_t r;
    while (true) {
        if (s_cartao == NULL && esp_timer_get_time() - s_ultima_tentativa_us >= REMONTAR_MS * 1000LL) {
            montar();
        }
        if (xQueueReceive(s_fila, &r, pdMS_TO_TICKS(1000)) != pdTRUE) {
            continue;
        }
        if (s_cartao == NULL) {
            s_descartados_sd++;
        } else if (gravar(&r)) {
            s_gravados++;
        } else {
            s_descartados_sd++;
            ESP_LOGW(TAG, "Falha ao gravar em %s (cartão removido?): desmontando", s_nome);
            desmontar();
        }
        publicar_contadores();
    }
}

esp_err_t historico_iniciar(aas_model_t *model)
{
    s_p_gravados = aas_prop_find(model, DIAG "SDRecords");
    s_p_descartados = aas_prop_find(model, DIAG "SDDropped");
    if (!s_p_gravados || !s_p_descartados) {
        ESP_LOGE(TAG, "Modelo sem SDRecords/SDDropped");
        return ESP_ERR_NOT_FOUND;
    }
    spi_bus_config_t barramento = {
        .mosi_io_num = PINO_MOSI,
        .miso_io_num = PINO_MISO,
        .sclk_io_num = PINO_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4000,
    };
    esp_err_t err = spi_bus_initialize(SPI2_HOST, &barramento, SDSPI_DEFAULT_DMA);
    if (err != ESP_OK) {
        return err;
    }
    s_fila = xQueueCreate(TAMANHO_FILA, sizeof(historico_registro_t));
    if (s_fila == NULL) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreatePinnedToCore(tarefa_historico, "historico", PILHA_TASK, NULL, PRIORIDADE_TASK,
                                NULL, NUCLEO_TASK) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

bool historico_ok(void)
{
    return s_montado;
}
