#define TESTES_UNITARIOS
#include "funcoes.c"
#include "my_mqtt.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void conferir_media(sensor_data media, float temp, float umid, float luz)
{
    assert(media.temp == temp);
    assert(media.umid == umid);
    assert(media.luz == luz);
}

static void testar_media(void)
{
    media_movel_data janela;
    assert(media_movel_reiniciar(&janela, 3));
    conferir_media(media_movel_inserir(&janela, (sensor_data){10, 40, 1000}), 10, 40, 1000);
    conferir_media(media_movel_inserir(&janela, (sensor_data){20, 50, 2000}), 15, 45, 1500);
    conferir_media(media_movel_inserir(&janela, (sensor_data){30, 60, 3000}), 20, 50, 2000);
    conferir_media(media_movel_inserir(&janela, (sensor_data){40, 70, 4000}), 30, 60, 3000);
    conferir_media(media_movel_inserir(&janela, (sensor_data){30, 60, 3000}), 100.0f / 3, 190.0f / 3, 10000.0f / 3);
    assert(!media_movel_reiniciar(&janela, 0));
    assert(!media_movel_reiniciar(&janela, TAMANHO_MEDIA_MAX + 1));
    assert(janela.tamanho == 3 && janela.quantidade == 3);
    assert(media_movel_reiniciar(&janela, 1));
    conferir_media(media_movel_inserir(&janela, (sensor_data){18, 48, 1500}), 18, 48, 1500);
    conferir_media(media_movel_inserir(&janela, (sensor_data){19, 42, 1550}), 19, 42, 1550);

    assert(media_movel_reiniciar(&janela, TAMANHO_MEDIA_MAX));
    for (int i = 0; i <= TAMANHO_MEDIA_MAX; i++) {
        sensor_data media = media_movel_inserir(&janela, (sensor_data){i, i + 20, i * 10});
        float esperada = i == TAMANHO_MEDIA_MAX ? (i + 1) / 2.0f : i / 2.0f;
        conferir_media(media, esperada, esperada + 20, esperada * 10);
    }
}

static void testar_alertas_e_rgb(void)
{
    const sensor_data limites = {30, 40, 1500};
    const cor_rgb esperadas[] = {
        COR_VERDE, COR_AMARELA, COR_AMARELA, COR_VERMELHA,
        COR_AMARELA, COR_VERMELHA, COR_VERMELHA, COR_VERMELHA
    };
    for (unsigned caso = 0; caso < sizeof(esperadas) / sizeof(esperadas[0]); caso++) {
        sensor_data media = {
            caso & 1 ? 31 : 29,
            caso & 2 ? 39 : 41,
            caso & 4 ? 1499 : 1501
        };
        estado_alertas_data alertas = avaliar_alertas(media, limites);
        assert(alertas.temp == ((caso & 1) != 0));
        assert(alertas.umid == ((caso & 2) != 0));
        assert(alertas.luz == ((caso & 4) != 0));
        assert(escolher_cor_rgb(alertas) == esperadas[caso]);

        // Na base, apenas a temperatura isolada mudava de amarelo para vermelho.
        cor_rgb cor_base = alertas.temp ? COR_VERMELHA : esperadas[caso];
        assert((escolher_cor_rgb(alertas) != cor_base) == (caso == 1));
    }

    estado_alertas_data iguais = avaliar_alertas(limites, limites);
    assert(!iguais.temp && !iguais.umid && !iguais.luz);
}

static unsigned testar_configuracoes(void)
{
    const int maximo_ms = 42949672;
    const struct {
        const char *topico;
        const char *payload;
        tipo_configuracao tipo;
        int inteiro;
        float decimal;
    } validos[] = {
        {"CEL080/Config/Periodo", "1000", CONFIG_PERIODO, 1000, 0},
        {"CEL080/Config/Periodo", "1500", CONFIG_PERIODO, 1500, 0},
        {"CEL080/Config/Periodo", "42949672", CONFIG_PERIODO, 42949672, 0},
        {"CEL080/Config/TamanhoMedia", "1", CONFIG_TAMANHO_MEDIA, 1, 0},
        {"CEL080/Config/TamanhoMedia", "50", CONFIG_TAMANHO_MEDIA, 50, 0},
        {"CEL080/Config/LimiteTemp", "  -2.5  ", CONFIG_LIMITE_TEMP, 0, -2.5f},
        {"CEL080/Config/LimiteUmidade", "0", CONFIG_LIMITE_UMID, 0, 0},
        {"CEL080/Config/LimiteUmidade", "100", CONFIG_LIMITE_UMID, 0, 100},
        {"CEL080/Config/LimiteLuz", "0", CONFIG_LIMITE_LUZ, 0, 0},
        {"CEL080/Config/LimiteLuz", "4095", CONFIG_LIMITE_LUZ, 0, 4095},
        {"CEL080/Config/IntervaloDisplay", "3000", CONFIG_INTERVALO_DISPLAY, 3000, 0},
    };
    const struct {
        const char *topico;
        const char *payload;
    } invalidos[] = {
        {"CEL080/Config/Desconhecido", "20"},
        {"CEL080/Config/Periodo", "999"},
        {"CEL080/Config/Periodo", "42949673"},
        {"CEL080/Config/Periodo", "99999999999999999999"},
        {"CEL080/Config/Periodo", "1000.5"},
        {"CEL080/Config/TamanhoMedia", "0"},
        {"CEL080/Config/TamanhoMedia", "51"},
        {"CEL080/Config/LimiteTemp", ""},
        {"CEL080/Config/LimiteTemp", "  "},
        {"CEL080/Config/LimiteTemp", "abc"},
        {"CEL080/Config/LimiteTemp", "30abc"},
        {"CEL080/Config/LimiteTemp", "30,5"},
        {"CEL080/Config/LimiteTemp", "NaN"},
        {"CEL080/Config/LimiteTemp", "inf"},
        {"CEL080/Config/LimiteTemp", "1e50"},
        {"CEL080/Config/LimiteUmidade", "-1"},
        {"CEL080/Config/LimiteUmidade", "3000"},
        {"CEL080/Config/LimiteLuz", "-1"},
        {"CEL080/Config/LimiteLuz", "4096"},
        {"CEL080/Config/IntervaloDisplay", "0"},
    };
    for (unsigned i = 0; i < sizeof(validos) / sizeof(validos[0]); i++) {
        configuracao_data config;
        assert(interpretar_configuracao(validos[i].topico, validos[i].payload, maximo_ms, &config));
        assert(config.tipo == validos[i].tipo);
        switch (config.tipo) {
        case CONFIG_PERIODO:
        case CONFIG_TAMANHO_MEDIA:
        case CONFIG_INTERVALO_DISPLAY:
            assert(config.valor.inteiro == validos[i].inteiro);
            break;
        case CONFIG_LIMITE_TEMP:
        case CONFIG_LIMITE_UMID:
        case CONFIG_LIMITE_LUZ:
            assert(config.valor.decimal == validos[i].decimal);
            break;
        }
    }
    for (unsigned i = 0; i < sizeof(invalidos) / sizeof(invalidos[0]); i++) {
        configuracao_data config = {.tipo = CONFIG_LIMITE_UMID, .valor.decimal = 40};
        assert(!interpretar_configuracao(invalidos[i].topico, invalidos[i].payload, maximo_ms, &config));
        assert(config.tipo == CONFIG_LIMITE_UMID && config.valor.decimal == 40);
    }
    return sizeof(validos) / sizeof(validos[0]) + sizeof(invalidos) / sizeof(invalidos[0]);
}

static void testar_debounce(void)
{
    const struct {
        uint32_t tick;
        bool pressionado;
        bool comando;
    } leituras[] = {
        {0, false, false}, {1, true, false}, {2, false, false},
        {3, true, false}, {4, true, false}, {5, true, false},
        {6, true, true}, {7, true, false}, {20, true, false},
        {21, false, false}, {22, true, false}, {23, false, false},
        {24, false, false}, {25, false, false}, {26, false, false},
        {27, true, false}, {28, true, false}, {29, true, false}, {30, true, true},
    };
    debounce_botao_data botao = {0};
    for (unsigned i = 0; i < sizeof(leituras) / sizeof(leituras[0]); i++) {
        assert(debounce_botao_atualizar(&botao, leituras[i].pressionado, leituras[i].tick, 3)
               == leituras[i].comando);
    }
    debounce_botao_data virada = {0};
    assert(!debounce_botao_atualizar(&virada, true, UINT32_MAX - 1, 3));
    assert(!debounce_botao_atualizar(&virada, true, 0, 3));
    assert(debounce_botao_atualizar(&virada, true, 1, 3));

    debounce_botao_data pressionado_no_boot = {.pressionado_estavel = true, .candidato = true};
    assert(!debounce_botao_atualizar(&pressionado_no_boot, true, 100, 3));
    assert(!debounce_botao_atualizar(&pressionado_no_boot, false, 101, 3));
    assert(!debounce_botao_atualizar(&pressionado_no_boot, false, 104, 3));
    assert(!debounce_botao_atualizar(&pressionado_no_boot, true, 105, 3));
    assert(debounce_botao_atualizar(&pressionado_no_boot, true, 108, 3));
}

static void testar_silenciamento(void)
{
    const evento_atuador_data silencio = {.tipo = ATUADOR_SILENCIAR};
    const evento_atuador_data normal = {.tipo = ATUADOR_ATUALIZAR_ALERTAS};
    const evento_atuador_data temperatura = {.tipo = ATUADOR_ATUALIZAR_ALERTAS, .alertas = {.temp = true}};
    const evento_atuador_data dois_alertas = {.tipo = ATUADOR_ATUALIZAR_ALERTAS, .alertas = {.temp = true, .umid = true}};
    const evento_atuador_data luminosidade = {.tipo = ATUADOR_ATUALIZAR_ALERTAS, .alertas = {.luz = true}};
    estado_atuador_data estado = {0};

    assert(!atualizar_atuador(&estado, normal));
    assert(!atualizar_atuador(&estado, silencio));
    assert(!estado.silenciado);
    assert(!atualizar_atuador(&estado, temperatura));
    assert(escolher_cor_rgb(estado.alertas) == COR_AMARELA);
    assert(!atualizar_atuador(&estado, silencio));
    assert(estado.silenciado && estado.alertas.temp);
    assert(escolher_cor_rgb(estado.alertas) == COR_AMARELA);
    assert(!atualizar_atuador(&estado, silencio));
    assert(!atualizar_atuador(&estado, dois_alertas));
    assert(escolher_cor_rgb(estado.alertas) == COR_VERMELHA);
    assert(!atualizar_atuador(&estado, luminosidade));
    assert(estado.silenciado && estado.alertas.luz);
    assert(!atualizar_atuador(&estado, normal));
    assert(!estado.silenciado && escolher_cor_rgb(estado.alertas) == COR_VERDE);
    assert(!atualizar_atuador(&estado, luminosidade));
    assert(atualizar_atuador(&estado, dois_alertas));
    assert(!atualizar_atuador(&estado, luminosidade));
    assert(atualizar_atuador(&estado, dois_alertas));
    assert(!atualizar_atuador(&estado, normal));
}

static void testar_entrada_mqtt(void)
{
    const char topico[] = "CEL080/Config/Periodo";
    const int tamanho_topico = sizeof(topico) - 1;
    const char limite[] = "0000000000000001000";
    mqtt_mensagem_recebida mensagem;
    configuracao_data config;
    assert(sizeof(limite) == sizeof(mensagem.mensagem));
    assert(mqtt_copiar_comando(&mensagem, topico, tamanho_topico, limite, 19, 19, 0));
    assert(strcmp(mensagem.mensagem, limite) == 0);
    assert(interpretar_configuracao(mensagem.topico, mensagem.mensagem, 42949672, &config));
    assert(config.tipo == CONFIG_PERIODO && config.valor.inteiro == 1000);

    assert(!mqtt_copiar_comando(&mensagem, topico, tamanho_topico, limite, 20, 20, 0));
    assert(!mqtt_copiar_comando(&mensagem, topico, 64, limite, 19, 19, 0));
    assert(!mqtt_copiar_comando(&mensagem, topico, tamanho_topico, limite, 10, 19, 0));
    assert(!mqtt_copiar_comando(&mensagem, topico, tamanho_topico, limite, 9, 19, 10));
    assert(!mqtt_copiar_comando(&mensagem, NULL, 0, limite, 9, 19, 10));
    assert(!mqtt_copiar_comando(&mensagem, topico, tamanho_topico, "1\x00" "2", 3, 3, 0));
    assert(!mqtt_copiar_comando(&mensagem, topico, tamanho_topico, "", 0, 0, 0));
    assert(strcmp(mensagem.mensagem, limite) == 0);
}

static void testar_fluxo_integrado(void)
{
    const char topico[] = "CEL080/Config/LimiteUmidade";
    mqtt_mensagem_recebida mensagem;
    configuracao_data config;
    sensor_data limites = {30, 40, 1500};
    media_movel_data janela;
    estado_atuador_data atuador = {0};

    assert(media_movel_reiniciar(&janela, 2));
    sensor_data media = media_movel_inserir(&janela, (sensor_data){28, 50, 2000});
    estado_alertas_data alertas = avaliar_alertas(media, limites);
    assert(!atualizar_atuador(&atuador, (evento_atuador_data){ATUADOR_ATUALIZAR_ALERTAS, alertas}));
    assert(escolher_cor_rgb(alertas) == COR_VERDE);

    assert(mqtt_copiar_comando(&mensagem, topico, sizeof(topico) - 1, "3000", 4, 4, 0));
    assert(!interpretar_configuracao(mensagem.topico, mensagem.mensagem, 42949672, &config));
    assert(!avaliar_alertas(media, limites).umid);

    // Reenvio do mesmo limite deve manter o parametro e o resultado.
    for (int envio = 0; envio < 2; envio++) {
        assert(mqtt_copiar_comando(&mensagem, topico, sizeof(topico) - 1, "60", 2, 2, 0));
        assert(interpretar_configuracao(mensagem.topico, mensagem.mensagem, 42949672, &config));
        assert(config.tipo == CONFIG_LIMITE_UMID);
        limites.umid = config.valor.decimal;
    }
    media = media_movel_inserir(&janela, (sensor_data){34, 60, 2200});
    conferir_media(media, 31, 55, 2100);
    alertas = avaliar_alertas(media, limites);
    assert(alertas.temp && alertas.umid && !alertas.luz);
    assert(atualizar_atuador(&atuador, (evento_atuador_data){ATUADOR_ATUALIZAR_ALERTAS, alertas}));
    assert(escolher_cor_rgb(alertas) == COR_VERMELHA);

    debounce_botao_data botao = {0};
    assert(!debounce_botao_atualizar(&botao, true, 0, 3));
    assert(debounce_botao_atualizar(&botao, true, 3, 3));
    assert(!atualizar_atuador(&atuador, (evento_atuador_data){.tipo = ATUADOR_SILENCIAR}));
    assert(atuador.silenciado && escolher_cor_rgb(atuador.alertas) == COR_VERMELHA);
    assert(alertas.temp && alertas.umid);

    media = media_movel_inserir(&janela, (sensor_data){24, 80, 2300});
    alertas = avaliar_alertas(media, limites);
    assert(!atualizar_atuador(&atuador, (evento_atuador_data){ATUADOR_ATUALIZAR_ALERTAS, alertas}));
    assert(!atuador.silenciado && escolher_cor_rgb(alertas) == COR_VERDE);
}

int main(void)
{
    testar_media();
    testar_alertas_e_rgb();
    unsigned configuracoes = testar_configuracoes();
    printf("OK: media movel, 8 combinacoes de alertas/RGB, igualdade e %u configuracoes.\n",
           configuracoes);
    testar_debounce();
    testar_silenciamento();
    puts("OK: debounce, silenciamento entre amostras, persistencia e rearme.");
    testar_entrada_mqtt();
    testar_fluxo_integrado();
    puts("OK: 8 casos de entrada MQTT e fluxo integrado de configuracao, amostra, alerta e silencio.");
    return 0;
}
