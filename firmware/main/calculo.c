#include "calculo.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define S_DESPREZIVEL_VA 0.5   /* abaixo disso o FP não tem significado (sem carga) */

void calc_configurar(calc_t *c, const calc_config_t *cfg)
{
    c->cfg = *cfg;
    /* Atraso total da corrente, em amostras: o da leitura alternada mais o do sensor de tensão
     * (se a tensão chega atrasada, a corrente precisa ser atrasada igualmente). */
    double amostras_por_grau = cfg->fs_hz / (cfg->f_rede_hz * 360.0);
    double atraso = cfg->atraso_amostragem + cfg->fase_graus * amostras_por_grau;
    double limite = CALC_HISTORICO - 2;
    if (atraso > limite) {
        atraso = limite;
    } else if (atraso < -limite) {
        atraso = -limite;
    }
    c->atraso_q8 = (int32_t)lround(atraso * 256.0);
    /* A interpolação linear é uma média ponderada de duas amostras: atenua o ruído branco do canal
     * interpolado. Só importa para a corrente (desconto do ruído em I_rms). */
    double f = (c->atraso_q8 > 0) ? (c->atraso_q8 & 0xff) / 256.0 : 0.0;
    c->ganho_ruido_i = sqrt((1 - f) * (1 - f) + f * f);
    long q = lround(cfg->fs_hz / (4.0 * cfg->f_rede_hz));
    c->atraso_q = (q < 1) ? 1 : (q > CALC_HIST_Q - 1) ? CALC_HIST_Q - 1 : (uint32_t)q;
}

void calc_iniciar(calc_t *c, const calc_config_t *cfg)
{
    memset(c, 0, sizeof(*c));
    calc_configurar(c, cfg);
}

/* Valor do canal atrasado de `atraso_q8` (> 0) amostras, em Q8, por interpolação linear entre
 * as duas amostras vizinhas no histórico. */
static int32_t atrasado_q8(const int32_t *hist, uint32_t pos, int32_t atraso_q8)
{
    uint32_t k = (uint32_t)atraso_q8 >> 8;
    int32_t frac = atraso_q8 & 0xff;
    int32_t a = hist[(pos - 1 - k) % CALC_HISTORICO];      /* amostra k passos atrás */
    int32_t b = hist[(pos - 2 - k) % CALC_HISTORICO];      /* amostra k + 1 passos atrás */
    return a * 256 + frac * (b - a);
}

void calc_amostra(calc_t *c, int32_t v_mv, int32_t i_mv)
{
    c->hist_v[c->pos % CALC_HISTORICO] = v_mv;
    c->hist_i[c->pos % CALC_HISTORICO] = i_mv;
    c->pos++;
    c->recebidas++;

    int32_t atraso = c->atraso_q8;
    uint32_t necessarias = (uint32_t)(abs(atraso) >> 8) + 2;
    if (c->recebidas < necessarias) {
        return; /* histórico ainda incompleto para interpolar */
    }

    /* Só um canal é atrasado: o outro usa a amostra mais recente. Com atraso D > 0, a corrente
     * de D amostras atrás corresponde ao mesmo instante que a tensão atual. */
    int64_t v, i;
    if (atraso >= 0) {
        v = (int64_t)v_mv * 256;
        i = atrasado_q8(c->hist_i, c->pos, atraso);
    } else {
        v = atrasado_q8(c->hist_v, c->pos, -atraso);
        i = (int64_t)i_mv * 256;
    }

    c->sv += v;
    c->si += i;
    c->svv += v * v;
    c->sii += i * i;
    c->svi += v * i;
    c->n++;

    /* Tensão alinhada guardada; com 1/4 de ciclo de histórico, acumula v(t − T/4)·i(t) para Q */
    c->hist_va[c->alinhadas % CALC_HIST_Q] = (int32_t)v;
    c->alinhadas++;
    if (c->alinhadas > c->atraso_q) {
        int64_t vq = c->hist_va[(c->alinhadas - 1 - c->atraso_q) % CALC_HIST_Q];
        c->sq += vq * i;
        c->svq += vq;
        c->siq += i;
        c->nq++;
    }
}

bool calc_fechar_janela(calc_t *c, calc_resultado_t *r)
{
    memset(r, 0, sizeof(*r));
    if (c->n == 0) {
        return false;
    }
    const double n = c->n;
    const double q8 = 256.0;
    double media_v = c->sv / n;                 /* Q8 */
    double media_i = c->si / n;
    double var_v = c->svv / n - media_v * media_v;   /* Q16 */
    double var_i = c->sii / n - media_i * media_i;
    double cov = c->svi / n - media_v * media_i;
    if (var_v < 0) {
        var_v = 0; /* arredondamento numérico com sinal nulo */
    }
    if (var_i < 0) {
        var_i = 0;
    }

    /* Q8 mV -> V no pino: / 256 / 1000 */
    double v_pino = sqrt(var_v) / q8 / 1000.0;
    double i_pino = sqrt(var_i) / q8 / 1000.0;
    double cov_pino = cov / (q8 * q8) / 1e6;
    double cov_q_pino = 0;
    if (c->nq > 0) {
        const double nq = c->nq;
        cov_q_pino = (c->sq / nq - (c->svq / nq) * (c->siq / nq)) / (q8 * q8) / 1e6;
    }

    r->v_rms = c->cfg.k_v * v_pino;
    r->i_rms = fabs(c->cfg.k_i) * i_pino;
    r->p_w = c->cfg.k_v * c->cfg.k_i * cov_pino;   /* o sinal de k_i corrige o sentido do sensor */
    r->q_var = c->cfg.k_v * c->cfg.k_i * cov_q_pino;
    if (r->i_rms < c->cfg.i_partida_a) {
        r->i_rms = 0;                                /* sem carga: só ruído do sensor de corrente */
        r->p_w = 0;
        r->q_var = 0;
    } else if (c->cfg.i_ruido_a > 0) {
        double ruido = c->cfg.i_ruido_a * c->ganho_ruido_i;
        double i2 = r->i_rms * r->i_rms - ruido * ruido;
        r->i_rms = (i2 > 0) ? sqrt(i2) : 0;
    }
    if (r->p_w != 0 || r->q_var != 0) {
        r->fi_graus = atan2(r->q_var, r->p_w) * 180.0 / M_PI;
    }
    r->s_va = r->v_rms * r->i_rms;
    if (r->s_va > S_DESPREZIVEL_VA) {
        r->fp = r->p_w / r->s_va;
        if (r->fp > 1.0) {
            r->fp = 1.0;
        } else if (r->fp < -1.0) {
            r->fp = -1.0;
        }
    }
    r->v_dc_mv = media_v / q8;
    r->i_dc_mv = media_i / q8;
    r->n = c->n;

    c->sv = c->si = c->svv = c->sii = c->svi = c->sq = c->svq = c->siq = 0;
    c->n = c->nq = 0;
    return true;
}
