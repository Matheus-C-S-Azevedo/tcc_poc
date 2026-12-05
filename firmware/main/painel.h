#pragma once

/*
 * Interface local da placa: dois LEDs e um botão (References/Projeto/pinagem.md).
 *
 * Em campo a placa não tem USB nem tela: os LEDs mostram, sem rede, se ela está medindo e qual a
 * falha, e o botão zera a energia acumulada.
 *   LED amarelo (GPIO 17): pisca curto 1 vez por segundo = firmware vivo.
 *   LED vermelho (GPIO 16): apagado = tudo certo; aceso = sem sinal dos sensores;
 *                           piscando rápido = sem Wi-Fi; 2 piscadas a cada 2 s = sem cartão SD.
 *   Botão (GPIO 18): segurar 5 s zera a energia acumulada (os dois LEDs piscam 3 vezes).
 */

#include "esp_err.h"

typedef enum {
    PAINEL_OK = 0,
    PAINEL_ERRO_SD,
    PAINEL_SEM_WIFI,
    PAINEL_SEM_SINAL,
} painel_estado_t;

/** @param zerar_energia chamada (na task do painel) quando o botão fica pressionado por 5 s. */
esp_err_t painel_iniciar(void (*zerar_energia)(void));

void painel_estado(painel_estado_t estado);
