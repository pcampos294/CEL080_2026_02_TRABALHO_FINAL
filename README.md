# Estação meteorológica com alerta via smartphone — CEL080

Projeto final da disciplina CEL080 — Software Embarcado, da UFJF. O firmware usa ESP32, ESP-IDF e FreeRTOS para medir temperatura, umidade e luminosidade, calcular médias móveis e sinalizar alertas no OLED, no LED RGB e no buzzer. O botão silencia o buzzer durante o episódio de alerta. Via MQTT, a estação publica as leituras e recebe ajustes pelo smartphone.

## Configurar, compilar e gravar

Instale o **ESP-IDF 5.5.1** para o alvo ESP32. A primeira compilação precisa de acesso à internet para o gerenciador de componentes baixar a biblioteca do DHT11. [Guia de instalação da Espressif](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/get-started/index.html)

Abra um terminal com o ambiente do ESP-IDF ativo. No Windows, use o terminal ESP-IDF PowerShell. Clone o repositório e execute os comandos dentro de [`src/`](src), que contém o `CMakeLists.txt` do projeto.

```sh
git clone https://github.com/pcampos294/CEL080_2026_02_TRABALHO_FINAL.git
cd CEL080_2026_02_TRABALHO_FINAL/src
idf.py --version
idf.py set-target esp32
idf.py menuconfig
```

Execute `set-target` na configuração inicial. Para ajustar apenas as opções de um projeto já configurado, abra o `menuconfig` diretamente.

| Menu | Configuração |
| --- | --- |
| `Wifi Configuration` | Para usar MQTT, informe `WiFi SSID` e `WiFi Password` da rede de 2,4 GHz. Deixe a senha vazia em rede aberta. Em `Broker URL`, informe a URI do broker que também será usado no smartphone. O valor inicial é `mqtt://mqtt.eclipseprojects.io`. |
| `Estacao meteorologica` | Os GPIOs padrão são 32 para o botão e 33 para o buzzer. |
| `SSD1306 Configuration` | A montagem usa os padrões de I²C, painel 128 × 64, SDA 21, SCL 22, reset 15 e porta I²C 0. |

Sem SSID, a estação opera com os sensores e a sinalização local. O `menuconfig` salva as opções em `sdkconfig`, que pode conter a senha da rede. Mantenha esse arquivo na sua cópia local.

Salve e feche o `menuconfig`. Conecte a placa por USB e identifique a porta serial. Em `src/`, execute os comandos abaixo, substituindo `COM10` pela porta da sua placa, como `/dev/ttyUSB0` no Linux.

```sh
idf.py build
idf.py -p COM10 flash monitor
```

O build gera os binários em `src/build/`. O monitor mostra os logs a 115200 baud. Pressione `Ctrl+]` para sair. Se preferir usar a extensão ESP-IDF do VS Code, abra a pasta `src/`, selecione o ESP-IDF 5.5.1 e o alvo `esp32`, e use o editor de configuração, o build e a gravação via UART da extensão. [Referência do `idf.py`](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32/api-guides/tools/idf-py.html)

## Ligações da montagem

| Sinal | GPIO | Configuração |
| --- | --- | --- |
| DHT11 (dados) | 4 | Interface digital de um fio. |
| LDR | 36 | Entrada do divisor resistivo no ADC1, canal 0. |
| LED RGB (R, G, B) | 25, 26, 27 | Ânodo comum, canais ativos em nível baixo. |
| OLED SSD1306 (SDA, SCL, RST) | 21, 22, 15 | I²C0, endereço `0x3C`. |
| Botão | 32 | Pull-up interno, fechamento para GND. |
| Buzzer | 33 | Buzzer ativo, acionado em nível alto. |

## MQTT no smartphone

No IoT MQTT Panel, crie uma conexão com o mesmo host e a mesma porta configurados em `Broker URL`. Adicione widgets de leitura nos tópicos abaixo. Para ajustar um parâmetro, configure um widget de publicação no tópico correspondente e envie o valor como texto numérico.

| Tópico publicado pela estação | Conteúdo |
| --- | --- |
| `CEL080/BancadaG/Temperatura` | Média em °C. |
| `CEL080/BancadaG/Umidade` | Média em %. |
| `CEL080/BancadaG/Luminosidade` | Média na escala ADC. |
| `CEL080/BancadaG/Alerta` | `TEMP_ALTA:<valor>`, `UMIDADE_BAIXA:<valor>`, `LUZ_BAIXA:<valor>` ou `NORMAL`. |

| Tópico de configuração | Valor |
| --- | --- |
| `CEL080/Config/Periodo` | Período de amostragem em ms, mínimo de 1000. |
| `CEL080/Config/TamanhoMedia` | Janela da média, de 1 a 50 amostras. |
| `CEL080/Config/LimiteTemp` | Limite de temperatura em °C. |
| `CEL080/Config/LimiteUmidade` | Limite de umidade, de 0 a 100%. |
| `CEL080/Config/LimiteLuz` | Limite de luminosidade, de 0 a 4095 na escala ADC. |
| `CEL080/Config/IntervaloDisplay` | Intervalo de troca de tela do OLED em ms, mínimo de 1. |

Use ponto como separador decimal. O monitor serial registra o descarte dos comandos inválidos.

## Testes unitários no computador

Com GCC instalado, execute estes comandos no PowerShell, a partir da raiz do repositório. Os testes exercitam a média móvel, as regras de alerta, o silenciamento e a validação das mensagens MQTT.

```powershell
$teste = Join-Path $env:TEMP 'cel080-teste-regras-estacao.exe'
gcc -std=c11 -Wall -Wextra -Werror -pedantic -I src/components/my_mqtt `
    src/components/my_mqtt/mqtt_mensagem.c src/main/testes_unitarios.c -o $teste
if ($LASTEXITCODE -eq 0) { & $teste }
```

Com os três grupos aprovados, o programa imprime três linhas iniciadas por `OK:`.

## Organização do firmware

- [`src/main/main.c`](src/main/main.c) prepara os periféricos, as filas e as tarefas FreeRTOS.
- [`src/main/funcoes.c`](src/main/funcoes.c) reúne as regras da estação e a implementação das tarefas.
- [`src/components/`](src/components) contém os componentes `wifi`, `my_mqtt` e `ssd1306`.
