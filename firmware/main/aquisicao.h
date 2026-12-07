#pragma once

#include <stdbool.h>
#include "aas_core.h"

/**
 * @brief Inicia a aquisição contínua de tensão e corrente (task no núcleo 1).
 *
 * Lê os fatores de calibração de TechnicalData/Calibration, amostra o ADC1 por DMA
 * (GPIO 4 = tensão, GPIO 5 = corrente, 6 kHz por canal) e, a cada janela de 1 s, escreve
 * OperationalData/Measurements e as métricas da aquisição em OperationalData/Diagnostics.
 */
esp_err_t aquisicao_iniciar(aas_model_t *model);

/** @brief true se a última janela foi válida (sensores alimentados e sinal na faixa). */
bool aquisicao_sinal_ok(void);

/**
 * @brief Salva a energia acumulada na NVS se ela aumentou ao menos 0,1 Wh e passou ao menos 60 s
 * do último salvamento. Chamar periodicamente do núcleo 0 (a escrita na flash pausa o cache).
 * Numa queda de energia perde-se no máximo ~60 s de consumo.
 */
void aquisicao_salvar_energia(void);

/** @brief Zera a energia acumulada (e o valor salvo na NVS). */
void aquisicao_zerar_energia(void);
