#pragma once

#include <stdbool.h>

/**
 * @brief Motivo do último reset, com o nome do ESP-IDF sem o prefixo ESP_RST_.
 *
 * Exemplos: "POWERON" (ligou a alimentação), "SW" (esp_restart), "PANIC" (falha
 * de software), "TASK_WDT" (watchdog), "BROWNOUT" (queda de tensão).
 */
const char *reset_info_motivo(void);

/** @brief true se o último reset foi causado por queda de tensão (brownout). */
bool reset_info_foi_brownout(void);
