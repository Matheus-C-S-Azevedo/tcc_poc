#pragma once

/*
 * Cálculo das grandezas elétricas a partir das amostras do ADC (C puro, sem dependência do
 * ESP-IDF: compila e é testado no computador, em test/host).
 *
 * As amostras chegam em pares (tensão, corrente), em mV no pino do ADC, com nível DC.
 * Cada janela acumula somas inteiras de 64 bits (Σv, Σi, Σv², Σi², Σv·i), sem guardar as
 * amostras; no fechamento:
 *   V_rms = k_v · √(Σv²/N − (Σv/N)²)        (o nível DC sai algebricamente)
 *   I_rms = k_i · √(Σi²/N − (Σi/N)²)
 *   P     = k_v · k_i · (Σv·i/N − (Σv/N)(Σi/N))
 *   S = V_rms · I_rms;  FP = P / S
 *
 * Alinhamento de fase: o ADC lê os canais alternadamente, então a corrente é amostrada depois da
 * tensão; e os sensores têm atrasos próprios (principalmente o ZMPT101B). Um dos canais é
 * atrasado por uma fração de amostra (interpolação linear), para que v e i do mesmo par
 * representem o mesmo instante.
 */

#include <stdbool.h>
#include <stdint.h>

#define CALC_HISTORICO 16   /* amostras guardadas por canal para o atraso fracionário */

typedef struct {
    double k_v;                     /* fator de calibração da tensão: V na rede por V RMS no pino */
    double k_i;                     /* fator de calibração da corrente: A por V RMS no pino */
    double fs_hz;                   /* taxa de amostragem de cada canal (ex.: 6000) */
    double f_rede_hz;               /* frequência da rede (60) */
    double atraso_amostragem;       /* quanto a corrente é amostrada depois da tensão, em amostras (0,5 com leitura alternada) */
    double fase_graus;              /* PhaseCorrection: atraso do canal de tensão (sensor) em relação ao de corrente, em graus */
} calc_config_t;

typedef struct {
    double v_rms;                   /* V */
    double i_rms;                   /* A */
    double p_w;                     /* potência ativa, W */
    double s_va;                    /* potência aparente, VA */
    double fp;                      /* fator de potência (0 quando S é desprezível) */
    double v_dc_mv;                 /* nível DC médio no pino de tensão, mV (diagnóstico) */
    double i_dc_mv;                 /* nível DC médio no pino de corrente, mV (diagnóstico) */
    uint32_t n;                     /* pares de amostras na janela */
} calc_resultado_t;

typedef struct {
    calc_config_t cfg;
    int32_t atraso_q8;              /* atraso total em 1/256 de amostra; > 0 atrasa a corrente, < 0 atrasa a tensão */
    int32_t hist_v[CALC_HISTORICO];
    int32_t hist_i[CALC_HISTORICO];
    uint32_t pos;                   /* próxima posição do histórico */
    uint32_t recebidas;             /* amostras recebidas desde o início (para o aquecimento do histórico) */
    int64_t sv, si, svv, sii, svi;  /* somas em unidades de mV/256 (Q8) */
    uint32_t n;
} calc_t;

/** Configura e zera o acumulador. */
void calc_iniciar(calc_t *c, const calc_config_t *cfg);

/** Muda os fatores de calibração e a correção de fase (vale a partir da próxima amostra). */
void calc_configurar(calc_t *c, const calc_config_t *cfg);

/** Acumula um par de amostras, em mV no pino do ADC. */
void calc_amostra(calc_t *c, int32_t v_mv, int32_t i_mv);

/**
 * Calcula as grandezas da janela e zera as somas (o histórico de fase é mantido).
 *
 * @return false se a janela não tem amostras.
 */
bool calc_fechar_janela(calc_t *c, calc_resultado_t *r);
