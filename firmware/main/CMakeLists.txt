idf_component_register(SRCS "main.c" "wifi.c" "opcua_server.c" "reset_info.c" "diagnostico.c" "tempo.c" "calculo.c" "aquisicao.c" "historico.c" "painel.c"
                    INCLUDE_DIRS "."
                    EMBED_TXTFILES "../../aas/energy_meter_aas.json")
