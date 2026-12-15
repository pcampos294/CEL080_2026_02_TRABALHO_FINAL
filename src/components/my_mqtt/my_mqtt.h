#ifndef MY_MQTT_H
#define MY_MQTT_H

#include <stdbool.h>

// Mensagem recebida do broker
// TODO: Nome em en
typedef struct {
    char topico[64];
    char mensagem[20];
} mqtt_mensagem_recebida;

bool mqtt_copiar_comando(mqtt_mensagem_recebida *mensagem, const char *topico, int tamanho_topico,
                        const char *dados, int tamanho_dados, int tamanho_total, int deslocamento);
bool mqtt_start(void);
bool mqtt_conectado(void);
bool mqtt_recebeu_conexao(void);
bool mqtt_publish(const char *topic, const char *msg);
bool mqtt_assinar_configuracoes(void);

#endif
