#include "painel.h"

#include <stdbool.h>
#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "painel";

#define GPIO_LED_VERMELHO  16
#define GPIO_LED_AMARELO   17
#define GPIO_BOTAO         18          /* ativo em nível alto, pull-down externo de 10 kΩ */

#define TICK_MS            50
#define SEGURAR_MS         5000

static volatile painel_estado_t s_estado = PAINEL_OK;
static void (*s_zerar)(void);

void painel_estado(painel_estado_t estado)
{
    s_estado = estado;
}

/* Padrão do LED vermelho em ticks de 50 ms, num ciclo de 2 s (40 ticks) */
static bool vermelho(painel_estado_t e, uint32_t t)
{
    switch (e) {
    case PAINEL_SEM_SINAL: return true;
    case PAINEL_SEM_WIFI:  return (t % 10) < 5;               /* 2 Hz */
    case PAINEL_ERRO_SD:   return t < 3 || (t >= 6 && t < 9); /* 2 piscadas curtas */
    default:               return false;
    }
}

static void piscar_confirmacao(void)
{
    for (int k = 0; k < 3; k++) {
        gpio_set_level(GPIO_LED_VERMELHO, 1);
        gpio_set_level(GPIO_LED_AMARELO, 1);
        vTaskDelay(pdMS_TO_TICKS(150));
        gpio_set_level(GPIO_LED_VERMELHO, 0);
        gpio_set_level(GPIO_LED_AMARELO, 0);
        vTaskDelay(pdMS_TO_TICKS(150));
    }
}

static void tarefa_painel(void *arg)
{
    uint32_t t = 0, segurando_ms = 0;
    bool feito = false;
    TickType_t ultimo = xTaskGetTickCount();
    while (true) {
        vTaskDelayUntil(&ultimo, pdMS_TO_TICKS(TICK_MS));
        t = (t + 1) % 40;
        bool botao = gpio_get_level(GPIO_BOTAO);
        if (botao) {
            segurando_ms += TICK_MS;
            if (segurando_ms >= SEGURAR_MS && !feito) {
                feito = true;
                ESP_LOGW(TAG, "Botão pressionado por %d s: zerando a energia", SEGURAR_MS / 1000);
                if (s_zerar) {
                    s_zerar();
                }
                piscar_confirmacao();
                ultimo = xTaskGetTickCount();
            }
        } else {
            segurando_ms = 0;
            feito = false;
        }
        /* Amarelo: batimento (100 ms a cada 1 s); aceso direto enquanto o botão está pressionado */
        gpio_set_level(GPIO_LED_AMARELO, botao ? 1 : ((t % 20) < 2));
        gpio_set_level(GPIO_LED_VERMELHO, vermelho(s_estado, t));
    }
}

esp_err_t painel_iniciar(void (*zerar_energia)(void))
{
    s_zerar = zerar_energia;
    gpio_config_t leds = {
        .pin_bit_mask = (1ULL << GPIO_LED_VERMELHO) | (1ULL << GPIO_LED_AMARELO),
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config_t botao = {
        .pin_bit_mask = 1ULL << GPIO_BOTAO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,   /* pull-down externo */
    };
    esp_err_t err = gpio_config(&leds);
    if (err == ESP_OK) {
        err = gpio_config(&botao);
    }
    if (err != ESP_OK) {
        return err;
    }
    if (xTaskCreatePinnedToCore(tarefa_painel, "painel", 3072, NULL, 2, NULL, 0) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
