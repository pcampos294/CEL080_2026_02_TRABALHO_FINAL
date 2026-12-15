#include <stdbool.h>
#include <stdint.h>
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef TESTES_UNITARIOS
#include <stdio.h>
#include <limits.h>
#include "nvs_flash.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <dht.h>
#include "driver/adc.h"
#include "driver/gpio.h"

#ifdef CONFIG_ESTACAO_ENSAIO_BANCADA
#include <inttypes.h>
#include "esp_timer.h"
#endif

#include "wifi.h"
#include "my_mqtt.h"

#include "ssd1306.h"
#endif

#define TAMANHO_MEDIA_MAX 50
#define PERIODO_MINIMO_MS 1000
#define LDR_VALOR_MAX 4095

#define SENSOR_TYPE DHT_TYPE_DHT11
#define DHT_GPIO_PIN GPIO_NUM_4

// LDR no GPIO 36 (ADC1, canal 0), conforme o codigo da atividade.
#define LDR_ADC_CHANNEL ADC1_CHANNEL_0

// LED RGB ativo em nivel baixo (anodo comum: nivel 0 acende o canal)
#define LED_VERMELHO_GPIO_PIN GPIO_NUM_25
#define LED_VERDE_GPIO_PIN GPIO_NUM_26
#define LED_AZUL_GPIO_PIN GPIO_NUM_27

#define BOTAO_POLL_MS 10
#define BOTAO_DEBOUNCE_MS 30

// Valores padrão dos parâmetros configuráveis
#define PERIODO_PADRAO_MS PERIODO_MINIMO_MS
#define TAMANHO_MEDIA_PADRAO 5
#define LIMITE_TEMP_PADRAO 30.0f
#define LIMITE_UMID_PADRAO 40.0f
#define LIMITE_LUZ_PADRAO 1500.0f // Valor ADC
#define INTERVALO_DISPLAY_PADRAO_MS 3000

// Regras da estacao. Os testes usam este bloco no computador.
typedef struct {
    float temp;
    float umid;
    float luz;
} sensor_data;

typedef struct {
    sensor_data buffer[TAMANHO_MEDIA_MAX];
    sensor_data soma;
    int tamanho;
    int indice;
    int quantidade;
} media_movel_data;

typedef struct {
    bool temp;
    bool umid;
    bool luz;
} estado_alertas_data;

typedef enum {
    COR_VERDE,
    COR_AMARELA,
    COR_VERMELHA
} cor_rgb;

typedef struct {
    bool pressionado_estavel;
    bool candidato;
    uint32_t desde;
} debounce_botao_data;

typedef enum {
    ATUADOR_ATUALIZAR_ALERTAS,
    ATUADOR_SILENCIAR
} tipo_evento_atuador;

typedef struct {
    tipo_evento_atuador tipo;
    estado_alertas_data alertas;
#if defined(CONFIG_ESTACAO_ENSAIO_BANCADA) && !defined(TESTES_UNITARIOS)
    int64_t media_recebida_us;
#endif
} evento_atuador_data;

typedef struct {
    estado_alertas_data alertas;
    bool silenciado;
} estado_atuador_data;

typedef enum {
    CONFIG_PERIODO,
    CONFIG_TAMANHO_MEDIA,
    CONFIG_LIMITE_TEMP,
    CONFIG_LIMITE_UMID,
    CONFIG_LIMITE_LUZ,
    CONFIG_INTERVALO_DISPLAY
} tipo_configuracao;

typedef struct {
    tipo_configuracao tipo;
    union {
        int inteiro;
        float decimal;
    } valor;
} configuracao_data;

bool media_movel_reiniciar(media_movel_data *janela, int tamanho)
{
    if (tamanho < 1 || tamanho > TAMANHO_MEDIA_MAX) {
        return false;
    }

    janela->soma = (sensor_data){0};
    janela->tamanho = tamanho;
    janela->indice = 0;
    janela->quantidade = 0;
    return true;
}

sensor_data media_movel_inserir(media_movel_data *janela, sensor_data amostra)
{
    // O indice aponta para a amostra mais antiga quando a janela esta cheia.
    if (janela->quantidade == janela->tamanho) {
        sensor_data antiga = janela->buffer[janela->indice];
        janela->soma.temp -= antiga.temp;
        janela->soma.umid -= antiga.umid;
        janela->soma.luz -= antiga.luz;
    } else {
        janela->quantidade++;
    }

    janela->buffer[janela->indice] = amostra;
    janela->soma.temp += amostra.temp;
    janela->soma.umid += amostra.umid;
    janela->soma.luz += amostra.luz;
    janela->indice = (janela->indice + 1) % janela->tamanho;

    return (sensor_data){
        .temp = janela->soma.temp / janela->quantidade,
        .umid = janela->soma.umid / janela->quantidade,
        .luz = janela->soma.luz / janela->quantidade,
    };
}

estado_alertas_data avaliar_alertas(sensor_data media, sensor_data limites)
{
    return (estado_alertas_data){
        .temp = media.temp > limites.temp,
        .umid = media.umid < limites.umid,
        .luz = media.luz < limites.luz,
    };
}

cor_rgb escolher_cor_rgb(estado_alertas_data alertas)
{
    int quantidade = alertas.temp + alertas.umid + alertas.luz;
    if (quantidade >= 2) {
        return COR_VERMELHA;
    }
    if (quantidade == 1) {
        return COR_AMARELA;
    }
    return COR_VERDE;
}

bool debounce_botao_atualizar(debounce_botao_data *botao, bool pressionado,
                             uint32_t agora, uint32_t intervalo)
{
    if (pressionado != botao->candidato) {
        botao->candidato = pressionado;
        botao->desde = agora;
        return false;
    }
    // A subtracao sem sinal tambem funciona na virada do contador de ticks.
    if (pressionado != botao->pressionado_estavel && agora - botao->desde >= intervalo) {
        botao->pressionado_estavel = pressionado;
        return pressionado;
    }
    return false;
}

// O silencio termina quando todos os alertas voltam a zero.
bool atualizar_atuador(estado_atuador_data *estado, evento_atuador_data evento)
{
    if (evento.tipo == ATUADOR_ATUALIZAR_ALERTAS) {
        estado->alertas = evento.alertas;
    }
    bool alerta_ativo = estado->alertas.temp || estado->alertas.umid || estado->alertas.luz;
    if (!alerta_ativo) {
        estado->silenciado = false;
    } else if (evento.tipo == ATUADOR_SILENCIAR) {
        estado->silenciado = true;
    }
    return escolher_cor_rgb(estado->alertas) == COR_VERMELHA && !estado->silenciado;
}

bool interpretar_configuracao(const char *topico, const char *payload, int intervalo_maximo_ms,
                              configuracao_data *configuracao)
{
    static const struct {
        const char *topico;
        tipo_configuracao tipo;
    } comandos[] = {
        {"CEL080/Config/Periodo", CONFIG_PERIODO},
        {"CEL080/Config/TamanhoMedia", CONFIG_TAMANHO_MEDIA},
        {"CEL080/Config/LimiteTemp", CONFIG_LIMITE_TEMP},
        {"CEL080/Config/LimiteUmidade", CONFIG_LIMITE_UMID},
        {"CEL080/Config/LimiteLuz", CONFIG_LIMITE_LUZ},
        {"CEL080/Config/IntervaloDisplay", CONFIG_INTERVALO_DISPLAY},
    };
    unsigned indice = 0;
    while (indice < sizeof(comandos) / sizeof(comandos[0]) &&
           strcmp(topico, comandos[indice].topico) != 0) {
        indice++;
    }
    if (indice == sizeof(comandos) / sizeof(comandos[0])) {
        return false;
    }

    configuracao_data resultado = {.tipo = comandos[indice].tipo};
    char *fim;
    errno = 0;
    switch (resultado.tipo) {
    case CONFIG_PERIODO:
    case CONFIG_TAMANHO_MEDIA:
    case CONFIG_INTERVALO_DISPLAY: {
        int minimo = resultado.tipo == CONFIG_PERIODO ? PERIODO_MINIMO_MS : 1;
        int maximo = resultado.tipo == CONFIG_TAMANHO_MEDIA ? TAMANHO_MEDIA_MAX : intervalo_maximo_ms;
        long valor = strtol(payload, &fim, 10);
        if (errno == ERANGE || valor < minimo || valor > maximo) {
            return false;
        }
        resultado.valor.inteiro = (int)valor;
        break;
    }
    case CONFIG_LIMITE_TEMP:
    case CONFIG_LIMITE_UMID:
    case CONFIG_LIMITE_LUZ: {
        float valor = strtof(payload, &fim);
        if (errno == ERANGE || !isfinite(valor) ||
            (resultado.tipo == CONFIG_LIMITE_UMID && (valor < 0 || valor > 100)) ||
            (resultado.tipo == CONFIG_LIMITE_LUZ && (valor < 0 || valor > LDR_VALOR_MAX))) {
            return false;
        }
        resultado.valor.decimal = valor;
        break;
    }
    }

    if (fim == payload) {
        return false;
    }
    while (isspace((unsigned char)*fim)) {
        fim++;
    }
    if (*fim != '\0') {
        return false;
    }

    *configuracao = resultado;
    return true;
}

#ifndef TESTES_UNITARIOS

// Tarefas da estacao e acesso aos perifericos do ESP32.
typedef struct {
    sensor_data media;
    estado_alertas_data alertas;
} relatorio_estacao_data;

SemaphoreHandle_t wificonnectedSemaphore;

// Filas de comunicação entre tasks
static QueueHandle_t fila_dht;             // Sensor DHT11 -> Processamento
static QueueHandle_t fila_alerta;          // Processamento -> Alerta
static QueueHandle_t fila_relatorio_mqtt; // Alerta -> MQTT
QueueHandle_t fila_mqtt_recebido;   // my_mqtt (MQTT_EVENT_DATA) -> MQTT
static QueueHandle_t fila_eventos_atuador; // Alerta e Botao -> Atuador
static QueueHandle_t fila_display;         // Processamento -> Display
static QueueHandle_t fila_estado_alertas_display; // Alerta -> Display

// Filas dedicadas de configuração (MQTT -> tasks)
static QueueHandle_t fila_config_periodo;
static QueueHandle_t fila_config_media;
static QueueHandle_t fila_config_limite_temp;
static QueueHandle_t fila_config_limite_umid;
static QueueHandle_t fila_config_limite_luz;
static QueueHandle_t fila_config_intervalo_display;

// Le os sensores e envia uma amostra para o processamento.
static void vTaskSensores(void *pvParameters)
{
    sensor_data amostra_lida;
    int periodo_ms = PERIODO_PADRAO_MS;
    int novo_periodo_ms;
    ESP_LOGI("Sensores", "Periodo inicial: %d ms", periodo_ms);
    while (1) {
        // Atualiza o período de amostragem caso uma nova configuração tenha chegado
        while (xQueueReceive(fila_config_periodo, &novo_periodo_ms, 0)) {
            periodo_ms = novo_periodo_ms;
            ESP_LOGI("Sensores", "Periodo aplicado: %d ms", periodo_ms);
        }

        // Lê a luminosidade (0 = escuro, 4095 = máxima luminosidade)
        amostra_lida.luz = adc1_get_raw(LDR_ADC_CHANNEL);

        // Envia a leitura para a Task Processamento apenas se for válida (LDR é descartado junto)
        if (dht_read_float_data(SENSOR_TYPE, DHT_GPIO_PIN, &amostra_lida.umid, &amostra_lida.temp) == ESP_OK) {
            ESP_LOGI("Sensores", "Leitura: temperatura=%.2f C | umidade=%.2f %% | luz=%.0f ADC",
                     amostra_lida.temp, amostra_lida.umid, amostra_lida.luz);
            ESP_ERROR_CHECK(xQueueSend(fila_dht, &amostra_lida, portMAX_DELAY) == pdPASS ? ESP_OK : ESP_FAIL);
        } else {
            ESP_LOGW("Sensores", "Falha na leitura do DHT; amostra descartada");
        }

        vTaskDelay(pdMS_TO_TICKS(periodo_ms));
    }
}

// Atualiza a media movel das tres grandezas.
static void vTaskProcessamento(void *pvParameters)
{
    sensor_data amostra_recebida_atual;
    sensor_data media;

    media_movel_data janela;
    int novo_tamanho_media;
    media_movel_reiniciar(&janela, TAMANHO_MEDIA_PADRAO);
    ESP_LOGI("Processamento", "Janela inicial: %d amostras", janela.tamanho);

    while (1) {
        if (xQueueReceive(fila_dht, &amostra_recebida_atual, portMAX_DELAY) != pdPASS) {
            continue;
        }

        // Atualiza N e reinicia a janela caso uma nova configuração tenha chegado
        while (xQueueReceive(fila_config_media, &novo_tamanho_media, 0)) {
            if (novo_tamanho_media != janela.tamanho && media_movel_reiniciar(&janela, novo_tamanho_media)) {
                ESP_LOGI("Processamento", "Janela aplicada: %d amostras", janela.tamanho);
            }
        }

        media = media_movel_inserir(&janela, amostra_recebida_atual);
        ESP_LOGI("Processamento", "Media (%d/%d amostras): temperatura=%.2f C | umidade=%.2f %% | luz=%.2f ADC",
                 janela.quantidade, janela.tamanho, media.temp, media.umid, media.luz);

        // Preserva a sequencia de amostras que alimenta o rearme do buzzer.
        ESP_ERROR_CHECK(xQueueSend(fila_alerta, &media, portMAX_DELAY) == pdPASS ? ESP_OK : ESP_FAIL);
        if (xQueueSend(fila_display, &media, 0) != pdPASS) {
            ESP_LOGW("Processamento", "Fila de medias do OLED cheia");
        }
    }
}

static void enviar_evento_atuador(evento_atuador_data evento)
{
    // Aguarda vaga para preservar a ordem dos eventos e o rearme ao voltar a zero alertas.
    ESP_ERROR_CHECK(xQueueSend(fila_eventos_atuador, &evento, portMAX_DELAY) == pdPASS ? ESP_OK : ESP_FAIL);
}

// Compara as medias com os limites e envia o estado dos alertas.
static void vTaskAlerta(void *pvParameters)
{
    sensor_data media_recebida;
    estado_alertas_data estado_alertas;

    float limite_temp = LIMITE_TEMP_PADRAO;
    float limite_umid = LIMITE_UMID_PADRAO;
    float limite_luz = LIMITE_LUZ_PADRAO;

    float novo_limite;
    ESP_LOGI("Limites", "Iniciais: temperatura > %.2f C | umidade < %.2f %% | luz < %.2f ADC",
             limite_temp, limite_umid, limite_luz);

    while (1) {
        if (xQueueReceive(fila_alerta, &media_recebida, portMAX_DELAY) != pdPASS) {
            continue;
        }
#ifdef CONFIG_ESTACAO_ENSAIO_BANCADA
        int64_t media_recebida_us = esp_timer_get_time();
#endif

        // Atualiza os limiares caso novas configurações tenham chegado
        while (xQueueReceive(fila_config_limite_temp, &novo_limite, 0)) {
            limite_temp = novo_limite;
        }
        while (xQueueReceive(fila_config_limite_umid, &novo_limite, 0)) {
            limite_umid = novo_limite;
        }
        while (xQueueReceive(fila_config_limite_luz, &novo_limite, 0)) {
            limite_luz = novo_limite;
        }

        // Estado atual de cada alerta (ativo/inativo)
        sensor_data limites = {limite_temp, limite_umid, limite_luz};
        estado_alertas = avaliar_alertas(media_recebida, limites);

        ESP_LOGI("Limites", "Em uso: temperatura > %.2f C | umidade < %.2f %% | luz < %.2f ADC",
                 limite_temp, limite_umid, limite_luz);
        ESP_LOGI("Alertas", "Temperatura=%s | umidade=%s | luz=%s",
                 estado_alertas.temp ? "ATIVO" : "inativo",
                 estado_alertas.umid ? "ATIVO" : "inativo",
                 estado_alertas.luz ? "ATIVO" : "inativo");

        // Silenciamento fica na tarefa do atuador. MQTT recebe o estado original.
        relatorio_estacao_data relatorio = {.media = media_recebida, .alertas = estado_alertas};
        enviar_evento_atuador((evento_atuador_data){
            .tipo = ATUADOR_ATUALIZAR_ALERTAS,
            .alertas = estado_alertas,
#ifdef CONFIG_ESTACAO_ENSAIO_BANCADA
            .media_recebida_us = media_recebida_us,
#endif
        });
        if (xQueueSend(fila_estado_alertas_display, &estado_alertas, 0) != pdPASS) {
            ESP_LOGW("Alertas", "Fila de alertas do OLED cheia");
        }
        if (xQueueSend(fila_relatorio_mqtt, &relatorio, 0) != pdPASS) {
            ESP_LOGW("Alertas", "Fila de relatorios MQTT cheia");
        }
    }
}

// Acende os canais do LED RGB indicados
static void led_rgb_set(bool vermelho, bool verde, bool azul)
{
    gpio_set_level(LED_VERMELHO_GPIO_PIN, !vermelho);
    gpio_set_level(LED_VERDE_GPIO_PIN, !verde);
    gpio_set_level(LED_AZUL_GPIO_PIN, !azul);
}

static void vTaskBotao(void *pvParameters)
{
    // Um botao ja pressionado na inicializacao deve ser solto antes de gerar comando.
    bool pressionado = gpio_get_level(CONFIG_ESTACAO_BOTAO_GPIO) == 0;
    debounce_botao_data botao = {
        .pressionado_estavel = pressionado,
        .candidato = pressionado,
    };
    TickType_t periodo = pdMS_TO_TICKS(BOTAO_POLL_MS);
    TickType_t debounce = pdMS_TO_TICKS(BOTAO_DEBOUNCE_MS);

    while (1) {
        vTaskDelay(periodo > 0 ? periodo : 1);
        pressionado = gpio_get_level(CONFIG_ESTACAO_BOTAO_GPIO) == 0;
        if (debounce_botao_atualizar(&botao, pressionado, xTaskGetTickCount(),
                                    debounce > 0 ? debounce : 1)) {
            enviar_evento_atuador((evento_atuador_data){.tipo = ATUADOR_SILENCIAR});
        }
    }
}

static void vTaskAtuador(void *pvParameters)
{
    estado_atuador_data estado = {0};
    evento_atuador_data evento;
    bool buzzer_ligado = false;
#ifdef CONFIG_ESTACAO_ENSAIO_BANCADA
    cor_rgb cor_anterior = COR_VERDE;
#endif

    while (1) {
        if (xQueueReceive(fila_eventos_atuador, &evento, portMAX_DELAY) != pdPASS) {
            continue;
        }

        bool ligar_buzzer = atualizar_atuador(&estado, evento);
        cor_rgb cor = escolher_cor_rgb(estado.alertas);
        led_rgb_set(cor != COR_VERDE, cor != COR_VERMELHA, false);

        bool mudou_buzzer = ligar_buzzer != buzzer_ligado;
        if (mudou_buzzer) {
            ESP_ERROR_CHECK(gpio_set_level(CONFIG_ESTACAO_BUZZER_GPIO, ligar_buzzer));
        }
#ifdef CONFIG_ESTACAO_ENSAIO_BANCADA
        if (cor != cor_anterior && evento.tipo == ATUADOR_ATUALIZAR_ALERTAS) {
            int64_t latencia_us = esp_timer_get_time() - evento.media_recebida_us;
            const char *cores[] = {"verde", "amarelo", "vermelho"};
            ESP_LOGI("Ensaio", "RGB=%s | buzzer=%s | media ate GPIO=%" PRId64 " us",
                     cores[cor], ligar_buzzer ? "ligado" : "desligado", latencia_us);
            cor_anterior = cor;
        }
#endif
        if (mudou_buzzer) {
            ESP_LOGI("Atuador", "Buzzer: %s", ligar_buzzer ? "ligado" : "desligado");
            buzzer_ligado = ligar_buzzer;
        }
    }
}

// Inicializa o display OLED via I2C
static void display_init(SSD1306_t *dev)
{
    i2c_master_init(dev, CONFIG_SDA_GPIO, CONFIG_SCL_GPIO, CONFIG_RESET_GPIO);

    ssd1306_init(dev, 128, 64);

    ssd1306_clear_screen(dev, false);
    ssd1306_contrast(dev, 0xff);
}

// Escreve uma linha inteira do display (completa com espaços para sobrescrever o conteúdo anterior)
static void display_linha(SSD1306_t *dev, int linha, const char *texto, bool invert)
{
    char linha_formatada[17];

    snprintf(linha_formatada, sizeof(linha_formatada), "%-16s", texto);
    ssd1306_display_text(dev, linha, linha_formatada, 16, invert);
}

// Exibe o indicador de alerta ativo/inativo na última linha (invertido quando ativo)
static void display_alerta(SSD1306_t *dev, bool alerta_ativo)
{
    display_linha(dev, 7, alerta_ativo ? "Alerta: ATIVO" : "Alerta: inativo", alerta_ativo);
}

// Exibe a tela indicada (0: temperatura, 1: umidade, 2: luminosidade)
static void display_tela(SSD1306_t *dev, int tela, sensor_data *media, estado_alertas_data *estado_alertas)
{
    char texto[17];

    switch (tela) {
        case 0:
            display_linha(dev, 0, "Temperatura", false);
            snprintf(texto, sizeof(texto), "%.1f C", media->temp);
            display_linha(dev, 3, texto, false);
            display_alerta(dev, estado_alertas->temp);
            break;
        case 1:
            display_linha(dev, 0, "Umidade", false);
            snprintf(texto, sizeof(texto), "%.1f %%", media->umid);
            display_linha(dev, 3, texto, false);
            display_alerta(dev, estado_alertas->umid);
            break;
        case 2:
            display_linha(dev, 0, "Luminosidade", false);
            snprintf(texto, sizeof(texto), "ADC: %d", (int) media->luz);
            display_linha(dev, 3, texto, false);
            snprintf(texto, sizeof(texto), "%d %%", (int) (media->luz * 100 / LDR_VALOR_MAX));
            display_linha(dev, 4, texto, false);
            display_alerta(dev, estado_alertas->luz);
            break;
    }
}

static void vTaskDisplay(void *pvParameters)
{
    // Estático para não ocupar a pilha da task (estrutura de ~1 KB)
    static SSD1306_t dev;

    sensor_data media_recebida;
    estado_alertas_data estado_alertas = {0}; // Nenhum alerta até a primeira avaliação
    bool possui_dados = false;
    bool atualizar_tela = false;

    int tela_atual = 0;
    int intervalo_display_ms = INTERVALO_DISPLAY_PADRAO_MS;
    int novo_intervalo_display_ms;
    ESP_LOGI("Display", "Intervalo inicial: %d ms", intervalo_display_ms);
    TickType_t instante_ultima_troca = 0;

    display_init(&dev);

    ssd1306_display_text(&dev, 0, "CEL080 BancadaG", 15, false);
    ssd1306_display_text(&dev, 3, "Aguardando dados", 16, false);

    while (1) {
        // Atualiza o intervalo de alternância caso uma nova configuração tenha chegado
        while (xQueueReceive(fila_config_intervalo_display, &novo_intervalo_display_ms, 0)) {
            intervalo_display_ms = novo_intervalo_display_ms;
            ESP_LOGI("Display", "Intervalo aplicado: %d ms", intervalo_display_ms);
        }

        // Mantém apenas as médias mais recentes
        while (xQueueReceive(fila_display, &media_recebida, 0)) {
            if (!possui_dados) {
                // Primeiros dados: sai da tela inicial
                ssd1306_clear_screen(&dev, false);
                instante_ultima_troca = xTaskGetTickCount();
                possui_dados = true;
            }
            atualizar_tela = true;
        }

        // Mantém apenas o estado de alertas mais recente
        while (xQueueReceive(fila_estado_alertas_display, &estado_alertas, 0)) {
            atualizar_tela = true;
        }

        if (!possui_dados) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        // Alterna para a próxima tela ao fim do intervalo
        if (xTaskGetTickCount() - instante_ultima_troca >= pdMS_TO_TICKS(intervalo_display_ms)) {
            tela_atual = (tela_atual + 1) % 3;
            instante_ultima_troca = xTaskGetTickCount();
            ssd1306_clear_screen(&dev, false);
            atualizar_tela = true;
        }

        // Redesenha apenas quando há dado novo ou troca de tela
        if (atualizar_tela) {
            display_tela(&dev, tela_atual, &media_recebida, &estado_alertas);
            atualizar_tela = false;
        }

        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

static void vTaskWifi(void *params)
{
    wifi_start(CONFIG_ESP_WIFI_SSID, CONFIG_ESP_WIFI_PASSWORD);
    vTaskDelete(NULL);
}

// Repassa uma configuração recebida do broker à fila dedicada da task correspondente
static void repassa_configuracao(mqtt_mensagem_recebida *mensagem)
{
    // Limita o intervalo para evitar overflow na multiplicacao em pdMS_TO_TICKS.
    uint32_t limite_conversao_ms = UINT32_MAX / configTICK_RATE_HZ;
    int maximo_ms = limite_conversao_ms > INT_MAX ? INT_MAX : (int)limite_conversao_ms;
    configuracao_data config;
    if (!interpretar_configuracao(mensagem->topico, mensagem->mensagem, maximo_ms, &config)) {
        ESP_LOGW("Configuracoes", "Configuracao rejeitada: %s", mensagem->topico);
        return;
    }

    BaseType_t enviada = pdFALSE;
    switch (config.tipo) {
    case CONFIG_PERIODO:
        enviada = xQueueSend(fila_config_periodo, &config.valor.inteiro, 0);
        break;
    case CONFIG_TAMANHO_MEDIA:
        enviada = xQueueSend(fila_config_media, &config.valor.inteiro, 0);
        break;
    case CONFIG_LIMITE_TEMP:
        enviada = xQueueSend(fila_config_limite_temp, &config.valor.decimal, 0);
        break;
    case CONFIG_LIMITE_UMID:
        enviada = xQueueSend(fila_config_limite_umid, &config.valor.decimal, 0);
        break;
    case CONFIG_LIMITE_LUZ:
        enviada = xQueueSend(fila_config_limite_luz, &config.valor.decimal, 0);
        break;
    case CONFIG_INTERVALO_DISPLAY:
        enviada = xQueueSend(fila_config_intervalo_display, &config.valor.inteiro, 0);
        break;
    }
    if (enviada != pdPASS) {
        ESP_LOGW("Configuracoes", "Fila cheia: %s", mensagem->topico);
    }
}

static bool publicar_relatorio(const relatorio_estacao_data *relatorio, bool *normal_publicado)
{
    char valor[64];
    sensor_data media = relatorio->media;
    estado_alertas_data alertas = relatorio->alertas;

    snprintf(valor, sizeof(valor), "%.2f", media.temp);
    if (!mqtt_publish("CEL080/BancadaG/Temperatura", valor)) {
        return false;
    }
    snprintf(valor, sizeof(valor), "%.2f", media.umid);
    if (!mqtt_publish("CEL080/BancadaG/Umidade", valor)) {
        return false;
    }
    snprintf(valor, sizeof(valor), "%d", (int)media.luz);
    if (!mqtt_publish("CEL080/BancadaG/Luminosidade", valor)) {
        return false;
    }

    if (alertas.temp || alertas.umid || alertas.luz) {
        *normal_publicado = false;
        if (alertas.temp) {
            snprintf(valor, sizeof(valor), "TEMP_ALTA:%.2f", media.temp);
            if (!mqtt_publish("CEL080/BancadaG/Alerta", valor)) {
                return false;
            }
        }
        if (alertas.umid) {
            snprintf(valor, sizeof(valor), "UMIDADE_BAIXA:%.2f", media.umid);
            if (!mqtt_publish("CEL080/BancadaG/Alerta", valor)) {
                return false;
            }
        }
        if (alertas.luz) {
            snprintf(valor, sizeof(valor), "LUZ_BAIXA:%d", (int)media.luz);
            if (!mqtt_publish("CEL080/BancadaG/Alerta", valor)) {
                return false;
            }
        }
    } else if (!*normal_publicado) {
        if (!mqtt_publish("CEL080/BancadaG/Alerta", "NORMAL")) {
            return false;
        }
        *normal_publicado = true;
    }
    return true;
}

// Envia os relatorios e recebe as configuracoes do painel.
static void vTaskMQTT(void *params)
{
    bool cliente_iniciado = false;
    bool assinado = false;
    bool normal_publicado = false;
    bool possui_relatorio = false;
    bool publicar = false;
    relatorio_estacao_data ultimo_relatorio;
    mqtt_mensagem_recebida mensagem;

    while (1) {
        bool recebeu_relatorio = xQueueReceive(fila_relatorio_mqtt, &ultimo_relatorio,
                                               pdMS_TO_TICKS(100)) == pdPASS;
        bool nova_conexao = mqtt_recebeu_conexao();
        if (nova_conexao || !mqtt_conectado()) {
            while (xQueueReceive(fila_relatorio_mqtt, &ultimo_relatorio, 0) == pdPASS) {
                recebeu_relatorio = true;
            }
        }
        if (recebeu_relatorio) {
            possui_relatorio = true;
            publicar = true;
        }
        if (!cliente_iniciado && xSemaphoreTake(wificonnectedSemaphore, 0) == pdTRUE) {
            cliente_iniciado = mqtt_start();
            if (!cliente_iniciado) {
                ESP_LOGE("MQTT", "Falha ao iniciar cliente");
            }
        }
        if (nova_conexao) {
            assinado = false;
            normal_publicado = false;
            publicar = possui_relatorio;
        }
        if (!mqtt_conectado()) {
            continue;
        }
        if (!assinado) {
            assinado = mqtt_assinar_configuracoes();
        }
        while (xQueueReceive(fila_mqtt_recebido, &mensagem, 0) == pdPASS) {
            repassa_configuracao(&mensagem);
        }
        if (publicar && publicar_relatorio(&ultimo_relatorio, &normal_publicado)) {
            publicar = false;
        }
    }
}

#endif
