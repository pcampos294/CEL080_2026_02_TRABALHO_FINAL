#include <stdio.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "esp_system.h"
#include "esp_event.h"
#include "esp_wifi.h"
#include "esp_netif.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"

#include "lwip/sockets.h"
#include "lwip/dns.h"
#include "lwip/netdb.h"

#include "esp_log.h"
#include "mqtt_client.h"

#include "my_mqtt.h"

static const char *TAG = "MQTT";

#define MQTT_CONECTADO_BIT BIT0
#define MQTT_NOVA_CONEXAO_BIT BIT1

static EventGroupHandle_t eventos_mqtt;

extern QueueHandle_t fila_mqtt_recebido;

static esp_mqtt_client_handle_t client;

static void
log_error_if_nonzero(const char *message, int error_code)
{
    if (error_code != 0)
    {
        ESP_LOGE(TAG, "Last error %s: 0x%x", message, error_code);
    }
}

static void mqtt_event_handler(void *handler_args, esp_event_base_t base, int32_t event_id, void *event_data)
{
    ESP_LOGD(TAG, "Event dispatched from event loop base=%s, event_id=%" PRIi32 "", base, event_id);
    esp_mqtt_event_handle_t event = event_data;
    switch ((esp_mqtt_event_id_t)event_id)
    {
    case MQTT_EVENT_CONNECTED:
        xEventGroupSetBits(eventos_mqtt, MQTT_CONECTADO_BIT | MQTT_NOVA_CONEXAO_BIT);
        break;
    case MQTT_EVENT_DISCONNECTED:
        xEventGroupClearBits(eventos_mqtt, MQTT_CONECTADO_BIT | MQTT_NOVA_CONEXAO_BIT);
        ESP_LOGI(TAG, "MQTT_EVENT_DISCONNECTED");
        break;
    case MQTT_EVENT_SUBSCRIBED:
        ESP_LOGI(TAG, "MQTT_EVENT_SUBSCRIBED, msg_id=%d", event->msg_id);
        break;
    case MQTT_EVENT_UNSUBSCRIBED:
        ESP_LOGI(TAG, "MQTT_EVENT_UNSUBSCRIBED, msg_id=%d", event->msg_id);
        break;
    case MQTT_EVENT_PUBLISHED:
        ESP_LOGI(TAG, "MQTT_EVENT_PUBLISHED, msg_id=%d", event->msg_id);
        break;
    case MQTT_EVENT_DATA: {
        mqtt_mensagem_recebida mensagem;
        if (!mqtt_copiar_comando(&mensagem, event->topic, event->topic_len,
                                event->data, event->data_len, event->total_data_len,
                                event->current_data_offset)) {
            ESP_LOGW(TAG, "Mensagem MQTT invalida ou incompleta");
            break;
        }
        ESP_LOGI(TAG, "MQTT_EVENT_DATA");
        ESP_LOGI(TAG, "Recebido: topico=%.*s | conteudo=%.*s",
                 event->topic_len, event->topic ? event->topic : "",
                 event->data_len, event->data ? event->data : "");
        if (xQueueSend(fila_mqtt_recebido, &mensagem, 0) != pdPASS) {
            ESP_LOGW(TAG, "Fila de mensagens MQTT recebidas cheia");
        }
        break;
    }
    case MQTT_EVENT_ERROR:
        ESP_LOGI(TAG, "MQTT_EVENT_ERROR");
        if (event->error_handle && event->error_handle->error_type == MQTT_ERROR_TYPE_TCP_TRANSPORT)
        {
            log_error_if_nonzero("reported from esp-tls", event->error_handle->esp_tls_last_esp_err);
            log_error_if_nonzero("reported from tls stack", event->error_handle->esp_tls_stack_err);
            log_error_if_nonzero("captured as transport's socket errno", event->error_handle->esp_transport_sock_errno);
            ESP_LOGI(TAG, "Last errno string (%s)", strerror(event->error_handle->esp_transport_sock_errno));
        }
        break;
    default:
        ESP_LOGI(TAG, "Other event id:%d", event->event_id);
        break;
    }
}

bool mqtt_start(void)
{
    esp_mqtt_client_config_t mqtt_cfg = {
        .broker.address.uri = CONFIG_BROKER_URL,
    };

    eventos_mqtt = xEventGroupCreate();
    if (!eventos_mqtt) {
        return false;
    }
    client = esp_mqtt_client_init(&mqtt_cfg);
    if (client && esp_mqtt_client_register_event(client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL) == ESP_OK &&
        esp_mqtt_client_start(client) == ESP_OK) {
        return true;
    }
    if (client) {
        esp_mqtt_client_destroy(client);
        client = NULL;
    }
    vEventGroupDelete(eventos_mqtt);
    eventos_mqtt = NULL;
    return false;
}

bool mqtt_conectado(void)
{
    return eventos_mqtt && (xEventGroupGetBits(eventos_mqtt) & MQTT_CONECTADO_BIT);
}

bool mqtt_recebeu_conexao(void)
{
    return eventos_mqtt &&
           (xEventGroupWaitBits(eventos_mqtt, MQTT_NOVA_CONEXAO_BIT, pdTRUE, pdFALSE, 0) &
            MQTT_NOVA_CONEXAO_BIT);
}

bool mqtt_publish(const char *topic, const char *msg)
{
    if (!mqtt_conectado()) {
        return false;
    }
    int msg_id = esp_mqtt_client_publish(client, topic, msg, 0, 1, 0);
    if (msg_id < 0) {
        ESP_LOGW(TAG, "Publicacao recusada: %s (%d)", topic, msg_id);
    }
    return msg_id >= 0;
}

bool mqtt_assinar_configuracoes(void)
{
    int msg_id = esp_mqtt_client_subscribe(client, "CEL080/Config/#", 0);
    if (msg_id < 0) {
        ESP_LOGW(TAG, "Falha ao solicitar assinatura das configuracoes (%d)", msg_id);
    }
    return msg_id >= 0;
}
