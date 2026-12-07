/* Executor dos testes do cálculo elétrico no computador. */
#include "unity.h"

void test_c1_tensao_127v(void);
void test_c2_resistiva_fp_1(void);
void test_c3_indutiva_60_graus(void);
void test_c4_sinal_nulo(void);
void test_c5_atraso_da_leitura_alternada(void);
void test_c6_correcao_de_fase_do_sensor(void);
void test_c7_ruido_e_quantizacao(void);
void test_c8_rms_verdadeiro_com_distorcao(void);
void test_c9_faixa_de_corrente(void);
void test_c10_sensor_de_corrente_invertido(void);
void test_c11_corrente_de_partida(void);
void test_c12_reativa_e_angulo(void);
void test_c13_ruido_de_corrente_descontado(void);
void test_c14_q_estavel_sem_ciclos_inteiros(void);

void setUp(void) {}
void tearDown(void) {}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_c1_tensao_127v);
    RUN_TEST(test_c2_resistiva_fp_1);
    RUN_TEST(test_c3_indutiva_60_graus);
    RUN_TEST(test_c4_sinal_nulo);
    RUN_TEST(test_c5_atraso_da_leitura_alternada);
    RUN_TEST(test_c6_correcao_de_fase_do_sensor);
    RUN_TEST(test_c7_ruido_e_quantizacao);
    RUN_TEST(test_c8_rms_verdadeiro_com_distorcao);
    RUN_TEST(test_c9_faixa_de_corrente);
    RUN_TEST(test_c10_sensor_de_corrente_invertido);
    RUN_TEST(test_c11_corrente_de_partida);
    RUN_TEST(test_c12_reativa_e_angulo);
    RUN_TEST(test_c13_ruido_de_corrente_descontado);
    RUN_TEST(test_c14_q_estavel_sem_ciclos_inteiros);
    return UNITY_END();
}
