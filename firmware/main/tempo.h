#pragma once

#include <stdbool.h>
#include <stddef.h>

/**
 * @brief Inicia a sincronização de horário por SNTP (não bloqueia).
 *
 * Chamar depois que a rede estiver conectada. O horário do sistema fica em UTC.
 */
void tempo_iniciar(void);

/** @brief Indica se o horário já foi sincronizado ao menos uma vez. */
bool tempo_sincronizado(void);

/** @brief Escreve o horário atual em ISO 8601 UTC ("AAAA-MM-DDThh:mm:ssZ"). */
void tempo_iso_agora(char *buf, size_t tamanho);
