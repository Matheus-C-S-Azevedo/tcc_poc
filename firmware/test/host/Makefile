# Testes do cálculo elétrico (main/calculo.c) no computador, sem placa.
#   make        compila e roda
#   make asan   idem, com AddressSanitizer + UndefinedBehaviorSanitizer

IDF_PATH  ?= $(HOME)/.espressif/v6.0.2/esp-idf
UNITY_DIR := $(IDF_PATH)/components/unity/unity/src

SRCS   := main.c test_calculo.c ../../main/calculo.c $(UNITY_DIR)/unity.c
CFLAGS := -std=gnu11 -O1 -g -Wall -Wextra -I../../main -I$(UNITY_DIR) -DUNITY_INCLUDE_DOUBLE
OUT    := build

.PHONY: test asan clean
test: $(OUT)/testes
	./$(OUT)/testes

asan: CFLAGS += -fsanitize=address,undefined -fno-omit-frame-pointer
asan: clean $(OUT)/testes
	./$(OUT)/testes

$(OUT)/testes: $(SRCS) ../../main/calculo.h
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) $(SRCS) -o $@ -lm

clean:
	rm -rf $(OUT)
