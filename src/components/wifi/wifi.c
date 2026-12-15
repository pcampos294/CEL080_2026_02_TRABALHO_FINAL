#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"

#include "lwip/err.h"
#include "lwip/sys.h"
#include "wifi.h"

#define WIFI_MAXIMUM_RETRY CONFIG_ESP_WIFI_MAXIMUM_RETRY
#define WIFI_RETRY_PAUSA_MS 5000

#define TAG "Wifi"

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT BIT1

static EventGroupHandle_t s_wifi_event_group;

extern SemaphoreHandle_t wificonnectedSemaphore;

static void solicitar_conexao(void)
{
    esp_err_t erro = esp_wifi_connect();
    if (erro != ESP_OK) {
        ESP_LOGW(TAG, "Falha ao solicitar conexao: %s", esp_err_to_name(erro));
        xEventGroupSetBits(s_wifi_event_group, WIFI_FAIL_BIT);
    }
}

static void event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    static int s_retry_num = 0;
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START)
    {
        solicitar_conexao();
    }
    else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED)
    {
        xEventGroupClearBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
        if (s_retry_num < WIFI_MAXIMUM_RETRY)
        {
            s_retry_num++;
            ESP_LOGI(TAG, "Tentativa %d de reconexao ao AP", s_retry_num);
            solicitar_conexao();
        }
        else
        {
            xEventGroupSetBits(s_wifi_event_group, WIFI_FAIL_BIT);
        }   
    }
    else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP)
    {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        ESP_LOGI(TAG, "got ip:" IPSTR, IP2STR(&event->ip_info.ip));
        s_retry_num = 0;
        xEventGroupClearBits(s_wifi_event_group, WIFI_FAIL_BIT);
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
        xSemaphoreGive(wificonnectedSemaphore);
    }
}

void wifi_start(const char *ssid, const char *senha)
{
    wifi_config_t config = {0};
    size_t tamanho_ssid = strlen(ssid);
    size_t tamanho_senha = strlen(senha);
    if (tamanho_ssid == 0) {
        ESP_LOGW(TAG, "SSID ausente. Estacao em operacao local.");
        return;
    }
    if (tamanho_ssid > sizeof(config.sta.ssid) || tamanho_senha > sizeof(config.sta.password)) {
        ESP_LOGE(TAG, "Configuracao Wi-Fi excede o tamanho aceito. Estacao em operacao local.");
        return;
    }
    memcpy(config.sta.ssid, ssid, tamanho_ssid);
    memcpy(config.sta.password, senha, tamanho_senha);

    s_wifi_event_group = xEventGroupCreate();
    if (s_wifi_event_group == NULL) {
        ESP_LOGE(TAG, "Sem memoria para o grupo de eventos Wi-Fi");
        return;
    }

    ESP_ERROR_CHECK(esp_netif_init());

    ESP_ERROR_CHECK(esp_event_loop_create_default());

    esp_netif_create_default_wifi_sta();

    wifi_init_config_t wifi_config = WIFI_INIT_CONFIG_DEFAULT();

    ESP_ERROR_CHECK(esp_wifi_init(&wifi_config));

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &event_handler, NULL));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(ESP_IF_WIFI_STA, &config));

    ESP_ERROR_CHECK(esp_wifi_start());

    while (1) {
        xEventGroupWaitBits(s_wifi_event_group, WIFI_FAIL_BIT, pdTRUE, pdFALSE, portMAX_DELAY);
        ESP_LOGW(TAG, "AP indisponivel. Nova tentativa em %d ms", WIFI_RETRY_PAUSA_MS);
        vTaskDelay(pdMS_TO_TICKS(WIFI_RETRY_PAUSA_MS));
        if (!(xEventGroupGetBits(s_wifi_event_group) & WIFI_CONNECTED_BIT)) {
            solicitar_conexao();
        }
    }
}
