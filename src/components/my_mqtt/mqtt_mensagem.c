#include "my_mqtt.h"

#include <string.h>

bool mqtt_copiar_comando(mqtt_mensagem_recebida *mensagem, const char *topico, int tamanho_topico,
                        const char *dados, int tamanho_dados, int tamanho_total, int deslocamento)
{
    // Um comando so entra na fila se estiver completo e couber com o terminador.
    if (!topico || !dados ||
        tamanho_topico <= 0 || tamanho_topico >= (int)sizeof(mensagem->topico) ||
        tamanho_dados <= 0 || tamanho_dados >= (int)sizeof(mensagem->mensagem) ||
        deslocamento != 0 || tamanho_dados != tamanho_total ||
        memchr(topico, '\0', tamanho_topico) || memchr(dados, '\0', tamanho_dados)) {
        return false;
    }
    *mensagem = (mqtt_mensagem_recebida){0};
    memcpy(mensagem->topico, topico, tamanho_topico);
    memcpy(mensagem->mensagem, dados, tamanho_dados);
    return true;
}
