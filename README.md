# Sistema IoT de Detecção de Quedas para Idosos (ODS 3)

Projeto da disciplina de Internet das Coisas (Universidade Presbiteriana Mackenzie).
Um ESP32 com acelerômetro MPU6050 detecta quedas e publica os eventos via **MQTT sobre TCP/IP**
em um broker público. LED e buzzer sinalizam o alarme localmente e podem ser comandados remotamente.
Tudo roda em **simulação**: circuito no [Wokwi](https://wokwi.com) e visualização em 3D no navegador.

- **Autora:** Marcella Eduarda dos Santos — RA 10722079
- **ODS:** 3 — Saúde e Bem-Estar
- **Vídeo (YouTube, não listado):(https://youtu.be/Mpq-Kd0QBec)
- **Artigo:** ver PDF entregue na plataforma da disciplina

## Estrutura

```
firmware/queda_idosos/   Firmware do ESP32 (queda_idosos.ino + deteccao_queda.h)
wokwi/                   Projeto Wokwi (sketch.ino, diagram.json, libraries.txt)
simulacao_web/           Simulação 3D (index.html + OldMan.glb) – assina o MQTT via WebSocket
tools/                   Medição de latência, emulador do dispositivo, testes e figuras
docs/imagens/            Diagrama de montagem, fluxograma e arquitetura
INICIAR.bat, servidor.ps1  Servidor local da simulação 3D (Windows)
```

## Hardware (simulado)

| Componente | Pino do ESP32 |
|---|---|
| MPU6050 SDA / SCL | GPIO21 / GPIO22 (I²C) |
| MPU6050 VCC / GND | 3V3 / GND |
| LED vermelho (+ resistor 220 Ω) | GPIO2 |
| Buzzer ativo | GPIO4 |
| Botão (silenciar), `INPUT_PULLUP` | GPIO5 |

![Montagem](docs/imagens/montagem.png)
![Fluxograma](docs/imagens/fluxograma.png)
![Arquitetura](docs/imagens/arquitetura.png)

## Detecção de queda

Magnitude do vetor de aceleração SVM = √(ax²+ay²+az²), a 50 Hz:

1. **Queda livre:** SVM < 0,5 g por ≥ 100 ms, seguida de
2. **Impacto:** SVM ≥ 1,5 g dentro de 500 ms.
3. Alternativa usada na demo do Wokwi: **inclinação sustentada** > 60° por 200 ms.

A lógica fica em `firmware/queda_idosos/deteccao_queda.h` e é testável no PC (veja abaixo).

## MQTT

- Broker: `broker.hivemq.com` — porta **1883 (TCP)** para o dispositivo e scripts; **8884 (WSS)** para o navegador.
- Prefixo dos tópicos: `upm/ods3/queda-idosos/`

| Tópico | Sentido | QoS / retain | Conteúdo |
|---|---|---|---|
| `telemetria` | dispositivo → broker | QoS 0, 1 Hz | `device_id`, aceleração, SVM, estado de LED/buzzer, `ts_ms` |
| `evento` | dispositivo → broker | retain | `tipo`, `metodo`, `svm_max`, `ts_ms` da queda |
| `status` | dispositivo → broker | QoS 1, retain, LWT | `online` / `offline` |
| `comando` | broker → dispositivo | QoS 1 | `silenciar`, `led_on`, `led_off`, `buzzer_on`, `buzzer_off`, `auto`, `ping` |
| `ack` | dispositivo → broker | — | confirmação do comando com `ts_ms` da ação |

`ts_ms` é o horário epoch em milissegundos obtido por NTP no ESP32.

## Como executar

### 1. Wokwi (dispositivo)

1. Crie um projeto ESP32 em wokwi.com.
2. Cole o conteúdo de `wokwi/sketch.ino`, `wokwi/diagram.json` e `wokwi/libraries.txt`.
3. Inicie a simulação (Wi-Fi `Wokwi-GUEST`, já configurado no sketch).
4. Para provocar a queda, selecione o MPU6050 e incline-o (ex.: eixo Y ≈ 90°) e depois retorne à posição vertical.

O `sketch.ino` é gerado a partir de `firmware/queda_idosos/` por `python tools/sync_wokwi.py`.

### 2. Simulação 3D

No Windows, execute `INICIAR.bat`. Em outros sistemas:

```bash
cd simulacao_web && python3 -m http.server 8765
```

Abra `http://localhost:8765` no navegador.

### 3. Hardware real (opcional)

Abra `firmware/queda_idosos/queda_idosos.ino` na Arduino IDE, instale as bibliotecas de `wokwi/libraries.txt`,
troque `SEU_WIFI` / `SUA_SENHA` pelos dados da sua rede e grave no ESP32.

### 4. Testes e medição de latência

```bash
python3 -m venv .venv && source .venv/bin/activate
pip install -r tools/requirements.txt
g++ -std=c++11 -I firmware/queda_idosos tools/teste_deteccao.cpp -o /tmp/teste && /tmp/teste
python tools/medir_latencia.py --calibrar        # com o Wokwi rodando
```

A medição faz 4 amostras do sensor (queda → chegada da mensagem no PC) e 4 de cada atuador
(comando → `ack`), calibra o relógio do PC contra o do dispositivo com pings e grava `medicoes.json`,
`medicoes.csv` e `medicoes.png`. Como o dispositivo é simulado, os valores indicam ordem de grandeza.

## Resultados

Latência MQTT medida no Wokwi com o broker `broker.hivemq.com` (4 medições por item; dados em `tools/medicoes.json`, `.csv` e `.png`):

| Medição | Sensor MPU6050 (ms) | Atuador LED (ms) | Atuador buzzer (ms) |
|---|---|---|---|
| 1 | 496,7 | −11,7 | 104,4 |
| 2 | 377,7 | 19,5 | 36,8 |
| 3 | 555,3 | 11,2 | 32,9 |
| 4 | 328,3 | 29,3 | 20,0 |
| **Média** | **439,5** | **12,1** | **48,5** |

![Latência](tools/medicoes.png)

Os valores vêm de um simulador e de uma calibração de relógio por pings (erro residual da ordem de metade do RTT, ~320 ms),
por isso o valor negativo no LED é ruído de calibração. Devem ser lidos como ordem de grandeza, não como desempenho de hardware real.

## Licença

MIT — veja [LICENSE](LICENSE).
