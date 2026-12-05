#pragma once

#include "aas_core.h"

/**
 * @brief Inicia a aquisição contínua de tensão e corrente (task no núcleo 1).
 *
 * Lê os fatores de calibração de TechnicalData/Calibration, amostra o ADC1 por DMA
 * (GPIO 4 = tensão, GPIO 5 = corrente, 6 kHz por canal) e, a cada janela de 1 s, escreve
 * OperationalData/Measurements e as métricas da aquisição em OperationalData/Diagnostics.
 */
esp_err_t aquisicao_iniciar(aas_model_t *model);
