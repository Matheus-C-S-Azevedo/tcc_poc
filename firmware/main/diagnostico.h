#pragma once

#include "aas_core.h"

/**
 * @brief Resolve os handles de OperationalData/Diagnostics no modelo.
 *
 * @param servidor Servidor OPC UA, para medir a folga da pilha dele (pode ser NULL).
 */
esp_err_t diagnostico_iniciar(aas_model_t *model, aas_server_t *servidor);

/** @brief Escreve o estado de operação (ex.: "Running", "NoSignal", "NoWiFi", "SDError"). */
void diagnostico_estado(const char *estado);

/** @brief Atualiza as métricas de memória, rede e tempo ligado (chamar a cada 1 s). */
void diagnostico_atualizar(void);

/** @brief Informa o servidor OPC UA quando ele sobe (depois do boot, ao conectar no Wi-Fi). */
void diagnostico_definir_servidor(aas_server_t *servidor);
