#pragma once

/*
 * Histórico das medições no cartão SD, em CSV (um arquivo por dia).
 *
 * A aquisição (núcleo 1) só coloca o registro numa fila, sem esperar; a task `historico`
 * (núcleo 0, prioridade baixa) monta o cartão e grava. Se o cartão travar, faltar ou estiver sem
 * alimentação (o módulo SD é alimentado pela Hi-Link: só no USB ele fica desligado), os registros
 * são descartados e contados em Diagnostics/SDDropped, e a montagem é tentada de novo a cada 10 s.
 */

#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "aas_core.h"
#include "esp_err.h"

typedef struct {
    time_t hora;            /* fim da janela, relógio do sistema (válido se hora_ok) */
    bool hora_ok;           /* SNTP já sincronizou */
    bool valido;            /* janela válida (sensores alimentados) */
    uint32_t uptime_s;
    float v_rms, i_rms, p_w, s_va, fp, fi_graus;
    double energia_wh;
} historico_registro_t;

/** Cria a fila e a task de gravação. O cartão é montado pela própria task (não atrasa o boot). */
esp_err_t historico_iniciar(aas_model_t *model);

/** Enfileira um registro sem bloquear. Fila cheia: descarta e conta. Seguro antes de iniciar. */
void historico_registrar(const historico_registro_t *r);

/** Cartão montado e gravando. */
bool historico_ok(void);
