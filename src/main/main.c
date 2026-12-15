// Inclui as tarefas e os tipos usados na inicializacao da estacao.
#include "funcoes.c"

#ifdef CONFIG_ESTACAO_ENSAIO_BANCADA
#include "esp_system.h"

#define HANDLE_ENSAIO(handle) (&(handle))

typedef struct {
    const char *nome;
    uint32_t pilha_bytes;
    TaskHandle_t handle;
} tarefa_ensaio_data;

static void executar_ensaio_bancada(const tarefa_ensaio_data *tarefas, size_t total_tarefas)
{
    const struct {
        const char *nome;
        sensor_data limites;
        int duracao_ms;
    } fases[] = {
        {"sem alertas", {.temp = 100.0f, .umid = 0.0f, .luz = 0.0f}, 15000},
        {"um alerta", {.temp = 0.0f, .umid = 0.0f, .luz = 0.0f}, 5000},
        {"dois alertas", {.temp = 0.0f, .umid = 100.0f, .luz = 0.0f}, 5000},
        {"retorno a zero alertas", {.temp = 100.0f, .umid = 0.0f, .luz = 0.0f}, 5000},
        {"um alerta", {.temp = 0.0f, .umid = 0.0f, .luz = 0.0f}, 5000},
        {"dois alertas", {.temp = 0.0f, .umid = 100.0f, .luz = 0.0f}, 5000},
        {"limites padrao", {.temp = LIMITE_TEMP_PADRAO, .umid = LIMITE_UMID_PADRAO,
                             .luz = LIMITE_LUZ_PADRAO}, 5000},
    };
    // O buffer contempla tambem as tarefas internas do ESP-IDF.
    static char estatisticas_cpu[4096];

    for (size_t fase = 0; fase < sizeof(fases) / sizeof(fases[0]); fase++) {
        ESP_LOGI("Ensaio", "Fase %u: %s", (unsigned)(fase + 1), fases[fase].nome);
        ESP_ERROR_CHECK(xQueueSend(fila_config_limite_temp, &fases[fase].limites.temp,
                                   portMAX_DELAY) == pdPASS ? ESP_OK : ESP_FAIL);
        ESP_ERROR_CHECK(xQueueSend(fila_config_limite_umid, &fases[fase].limites.umid,
                                   portMAX_DELAY) == pdPASS ? ESP_OK : ESP_FAIL);
        ESP_ERROR_CHECK(xQueueSend(fila_config_limite_luz, &fases[fase].limites.luz,
                                   portMAX_DELAY) == pdPASS ? ESP_OK : ESP_FAIL);
        vTaskDelay(pdMS_TO_TICKS(fases[fase].duracao_ms));

        ESP_LOGI("Ensaio", "Fase %u | heap livre=%" PRIu32 " B | menor heap livre=%" PRIu32 " B",
                 (unsigned)(fase + 1), esp_get_free_heap_size(), esp_get_minimum_free_heap_size());
        for (size_t i = 0; i < total_tarefas; i++) {
            unsigned pilha_livre = (unsigned)uxTaskGetStackHighWaterMark(tarefas[i].handle);
            ESP_LOGI("Ensaio", "%s | pilha alocada=%" PRIu32 " B | menor pilha livre=%u B",
                     tarefas[i].nome, tarefas[i].pilha_bytes, pilha_livre);
        }
        vTaskGetRunTimeStats(estatisticas_cpu);
        ESP_LOGI("Ensaio", "CPU acumulada desde o boot (fase %u):\n%s",
                 (unsigned)(fase + 1), estatisticas_cpu);
    }
    ESP_LOGI("Ensaio", "Concluido; limites padrao restaurados");
}
#else
#define HANDLE_ENSAIO(handle) NULL
#endif

void app_main(void)
{
    // Inicializa a memoria usada para armazenar configuracoes do ESP32.
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND)
    {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    wificonnectedSemaphore = xSemaphoreCreateBinary();

    // Cria as filas antes de iniciar as tarefas que enviam e recebem dados.
    fila_dht = xQueueCreate(5, sizeof(sensor_data));
    fila_alerta = xQueueCreate(5, sizeof(sensor_data));
    fila_relatorio_mqtt = xQueueCreate(5, sizeof(relatorio_estacao_data));
    fila_mqtt_recebido = xQueueCreate(5, sizeof(mqtt_mensagem_recebida));
    fila_eventos_atuador = xQueueCreate(5, sizeof(evento_atuador_data));
    fila_display = xQueueCreate(5, sizeof(sensor_data));
    fila_estado_alertas_display = xQueueCreate(5, sizeof(estado_alertas_data));

    // Cada parametro recebido por MQTT tem uma fila para a tarefa que o utiliza.
    fila_config_periodo = xQueueCreate(5, sizeof(int));
    fila_config_media = xQueueCreate(5, sizeof(int));
    fila_config_limite_temp = xQueueCreate(5, sizeof(float));
    fila_config_limite_umid = xQueueCreate(5, sizeof(float));
    fila_config_limite_luz = xQueueCreate(5, sizeof(float));
    fila_config_intervalo_display = xQueueCreate(5, sizeof(int));

    if (!wificonnectedSemaphore || !fila_dht || !fila_alerta || !fila_relatorio_mqtt ||
        !fila_mqtt_recebido || !fila_eventos_atuador || !fila_display || !fila_estado_alertas_display ||
        !fila_config_periodo || !fila_config_media || !fila_config_limite_temp ||
        !fila_config_limite_umid || !fila_config_limite_luz || !fila_config_intervalo_display) {
        ESP_ERROR_CHECK(ESP_ERR_NO_MEM);
    }

    gpio_reset_pin(DHT_GPIO_PIN);
    gpio_set_direction(DHT_GPIO_PIN, GPIO_MODE_INPUT);

    // Configura o ADC do LDR antes da criação das tasks
    adc1_config_width(ADC_WIDTH_BIT_12);
    adc1_config_channel_atten(LDR_ADC_CHANNEL, ADC_ATTEN_DB_11);

    // Configura os pinos do LED RGB como saída
    gpio_reset_pin(LED_VERMELHO_GPIO_PIN);
    gpio_set_direction(LED_VERMELHO_GPIO_PIN, GPIO_MODE_OUTPUT);
    gpio_reset_pin(LED_VERDE_GPIO_PIN);
    gpio_set_direction(LED_VERDE_GPIO_PIN, GPIO_MODE_OUTPUT);
    gpio_reset_pin(LED_AZUL_GPIO_PIN);
    gpio_set_direction(LED_AZUL_GPIO_PIN, GPIO_MODE_OUTPUT);

    // Estado inicial do LED RGB: verde (nenhum alerta)
    led_rgb_set(false, true, false);

    // Com pull-up, o botao pressionado coloca o pino em nivel baixo.
    ESP_ERROR_CHECK(gpio_reset_pin(CONFIG_ESTACAO_BOTAO_GPIO));
    ESP_ERROR_CHECK(gpio_set_pull_mode(CONFIG_ESTACAO_BOTAO_GPIO, GPIO_PULLUP_ONLY));
    ESP_ERROR_CHECK(gpio_set_direction(CONFIG_ESTACAO_BOTAO_GPIO, GPIO_MODE_INPUT));

    // O buzzer é ativo em nível alto e começa desligado.
    ESP_ERROR_CHECK(gpio_reset_pin(CONFIG_ESTACAO_BUZZER_GPIO));
    ESP_ERROR_CHECK(gpio_set_level(CONFIG_ESTACAO_BUZZER_GPIO, 0));
    ESP_ERROR_CHECK(gpio_set_direction(CONFIG_ESTACAO_BUZZER_GPIO, GPIO_MODE_OUTPUT));

#ifdef CONFIG_ESTACAO_ENSAIO_BANCADA
    TaskHandle_t atuador, botao, display, alerta;
    TaskHandle_t processamento, sensores, mqtt, wifi;
#endif

    // Inicia as tarefas locais antes das tarefas de rede.
    ESP_ERROR_CHECK(xTaskCreate(vTaskAtuador, "Atuador", 4096, NULL, 2, HANDLE_ENSAIO(atuador)) == pdPASS
                    ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreate(vTaskBotao, "Botao", 2048, NULL, 2, HANDLE_ENSAIO(botao)) == pdPASS
                    ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreate(vTaskDisplay, "Display", 4096, NULL, 2, HANDLE_ENSAIO(display)) == pdPASS
                    ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreate(vTaskAlerta, "Alerta", 4096, NULL, 2, HANDLE_ENSAIO(alerta)) == pdPASS
                    ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreate(vTaskProcessamento, "Processamento", 4096, NULL, 2,
                                HANDLE_ENSAIO(processamento)) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreate(vTaskSensores, "Leitura DHT", 4096, NULL, 2, HANDLE_ENSAIO(sensores)) == pdPASS
                    ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreate(vTaskMQTT, "Comunicacao com o Broker", 4096, NULL, 3,
                                HANDLE_ENSAIO(mqtt)) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreate(vTaskWifi, "Wi-Fi", 4096, NULL, 4, HANDLE_ENSAIO(wifi)) == pdPASS
                    ? ESP_OK : ESP_ERR_NO_MEM);

#ifdef CONFIG_ESTACAO_ENSAIO_BANCADA
    const tarefa_ensaio_data tarefas[] = {
        {"Atuador", 4096, atuador},
        {"Botao", 2048, botao},
        {"Display", 4096, display},
        {"Alerta", 4096, alerta},
        {"Processamento", 4096, processamento},
        {"Leitura DHT", 4096, sensores},
        {"Comunicacao com o Broker", 4096, mqtt},
        {"Wi-Fi", 4096, wifi},
    };
    executar_ensaio_bancada(tarefas, sizeof(tarefas) / sizeof(tarefas[0]));
#endif
}
