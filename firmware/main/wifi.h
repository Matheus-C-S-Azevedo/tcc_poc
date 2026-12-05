#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_netif_ip_addr.h"

/**
 * @brief Conecta na rede definida em CONFIG_TCC_WIFI_SSID e aguarda receber IP.
 *
 * Após a primeira conexão, reconecta sozinho se a rede cair.
 *
 * @param timeout_ms Tempo máximo de espera pelo IP.
 * @param ip         Recebe o IP atribuído à placa.
 */
esp_err_t wifi_conectar(uint32_t timeout_ms, esp_ip4_addr_t *ip);

/**
 * @brief Inicia o Wi-Fi sem esperar a conexão. Reconecta sozinho, indefinidamente: depois de uma
 * queda de energia o roteador costuma voltar depois da placa.
 */
esp_err_t wifi_iniciar(void);

/** @brief true se há conexão com IP; nesse caso preenche `ip` (pode ser NULL). */
bool wifi_conectado(esp_ip4_addr_t *ip);
