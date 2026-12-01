# LiBraille Firmware

Firmware em C++ para **ESP32-C3 SuperMini** responsável pelo acionamento eletromecânico da cela Braille de 6 pontos (via driver **PCA9685** e 6 micro servos **SG90**), leitura de arquivos binários armazenados na memória Flash (**LittleFS**), recepção via **Web Serial** e painel web local para calibragem e demonstração.

## Estrutura do Repositório

```text
libraille-firmware/
├── src/
│   └── libraille_firmware.ino   # Código principal gravado no ESP32-C3
├── docs/
│   └── pinout.md                # Diagrama de ligações e pinagem do hardware
├── .gitignore                   # Exclusão de arquivos temporários de compilação
└── README.md                    # Documentação e guia de gravação
```

## Hardware e Pinagem

* **Microcontrolador:** ESP32-C3 SuperMini (com placa de expansão)
* **Driver PWM:** Módulo I2C PCA9685 (endereço `0x40`, frequência `50 Hz`)
* **Atuadores:** 6x Micro Servos SG90 (1 por ponto Braille)
* **Controles Físicos:** 3x Push Buttons com `INPUT_PULLUP`
* **Alimentação:** 5V externo (power bank ou fonte USB-C)

| Componente | Pino ESP32-C3 / Canal PCA | Função |
| :--- | :--- | :--- |
| **SDA (I2C)** | `GPIO 8` | Comunicação de dados com PCA9685 |
| **SCL (I2C)** | `GPIO 9` | Clock I2C com PCA9685 |
| **Botão 1 (◀)** | `GPIO 2` | Retroceder cela / Início da palavra / Diminuir velocidade |
| **Botão 2 (●)** | `GPIO 3` | Play/Pause / Bookmark / Barra de progresso / Apagar livro |
| **Botão 3 (▶)** | `GPIO 4` | Avançar cela / Próxima palavra / Aumentar velocidade |
| **Pontos Braille 1 a 6** | Canais PCA `0, 1, 2, 3, 4, 6` | Acionamento individual dos 6 pinos táteis |

## Funcionalidades Principais

* **Leitura Offline (LittleFS + Preferences):** Armazena arquivos `.bin` de até **65.536 bytes** (1 byte por cela Braille) e salva o marcador de leitura (`pos`) na memória não volátil.
* **Transferência Web Serial (`115200 bps`):** Recebe arquivos convertidos pelo site via USB (Chrome/Edge) com verificação de integridade **CRC32** e gravação segura via arquivo temporário.
* **Controles Físicos Intuitivos:**
  * **Toque curto (B1 / B3):** Navega cela a cela no modo manual ou ajusta o intervalo (`0,5s` a `4,0s`) no modo automático.
  * **Segurar 0,7s (B1 / B3):** Pula para o início da palavra anterior ou próxima palavra.
  * **Toque curto (B2):** Alterna entre leitura manual e automática.
  * **Duplo clique (B2):** Salva marcador de página na Flash.
  * **Segurar 1,4s (B2):** Exibe barra de progresso tátil (1 a 6 pinos levantados).
  * **Segurar 10s (B2):** Apaga o livro salvo e retorna ao modo de demonstração.
  * **B1 + B2 + B3 juntos:** Ativa o **Modo Bolso** (recolhe todos os pinos e corta o sinal PWM).
* **Modo Vitrine Automático:** Após 3 minutos de inatividade, exibe o nome *LiBraille* em Braille seguido de onda tátil, repetindo o ciclo a cada 4 minutos.
* **Console Desenvolvedor Wi-Fi (`192.168.4.1`):** Cria o ponto de acesso `LiBraille-Dev` com espelhamento ao vivo da cela, envio de texto em tempo real, calibragem individual dos pulsos PWM (`150` a `550`), exportação de arrays em C++ e atualização **OTA** (`.bin`).

## Como Compilar e Gravar

1. **Ambiente:** Instale a **Arduino IDE** (2.x) com o pacote de placas **esp32** (Espressif Systems).
2. **Bibliotecas necessárias:**
   * `Adafruit PWM Servo Driver Library`
   * Bibliotecas nativas do core ESP32 (`Wire`, `LittleFS`, `Preferences`, `WiFi`, `WebServer`, `Update`).
3. **Configuração da placa:**
   * Selecione **ESP32C3 Dev Module**.
   * Habilite **USB CDC On Boot: Enabled** (necessário para comunicação Web Serial).
   * Configure **Partition Scheme** com suporte a **LittleFS** (ex.: *Default 4MB with spiffs/littlefs*).
4. **Gravação:** Conecte o ESP32-C3 via USB, selecione a porta COM correspondente e clique em **Upload**.

## Protocolo Web Serial

| Comando (Host → ESP32) | Resposta (ESP32 → Host) | Descrição |
| :--- | :--- | :--- |
| `INFO\n` | `ID:<chip_id>\|BYTES:<n>` | Retorna identificador único da placa e tamanho do livro atual |
| `TRANSFER:<bytes>:<crc32>\n` | `READY` → *(bytes)* → `OK:TRANSFERIDO\|ID:<chip_id>` | Inicia gravação binária com validação CRC32 (hexadecimal) |