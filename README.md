# Detector de objetos UNISC

A câmera OV2640 captura quadros de 320 × 240. O K210 executa o Tiny YOLOv2 na KPU e desenha caixas, nomes em português e porcentagens de confiança sobre a imagem no LCD ST7789. O LCD usa SPI0 a 15 MHz, conforme o esquemático do kit.

## Demonstração em sala

Comece por uma garrafa, uma cadeira ou uma pessoa. Depois experimente um monitor ou uma TV. A confiança pode variar com luz, distância e ângulo. A imagem continua no LCD mesmo quando o modelo não reconhece nenhum objeto.a

O modelo VOC tem 20 classes, incluindo monitor/TV. Para demonstrar também mouse, teclado, celular e chave, será necessário treinar um detector com essas classes e exportar um modelo compatível com a KPU do K210. A Sipeed fornece um fluxo de treinamento YOLOv2 para essa família. Ao trocar o modelo, ajuste também as classes, âncoras, dimensões e formato de saída em `src/detector.cpp`. [maix_train](https://github.com/sipeed/maix_train)

## Compilar e gravar no Windows

Na raiz do projeto, com PlatformIO disponível no PowerShell, baixe o modelo de 20 classes. O firmware incorpora o arquivo na compilação e roda sem cartão SD. As âncoras vêm do exemplo YOLOv2 da Sipeed. [Arquivo do modelo](https://github.com/AiDude-io/CorgiDude/blob/master/models/yolo2/20class.kmodel) · [Exemplo YOLOv2](https://github.com/sipeed/MaixPy-v1_scripts/blob/master/machine_vision/yolov2_20class.py)

```powershell
New-Item -ItemType Directory -Force .pio | Out-Null
curl.exe --fail --location --output .pio/20class.kmodel https://raw.githubusercontent.com/AiDude-io/CorgiDude/master/models/yolo2/20class.kmodel
if ($LASTEXITCODE -ne 0) { throw 'Falha ao baixar o modelo' }
if ((Get-FileHash .pio/20class.kmodel).Hash -ne '2F17FE55978CB3EEAE185F930AA0244D59B9CC4AE23117203F86361FD6BC79EB') {
    throw 'O arquivo do modelo tem um hash diferente do esperado'
}
pio run -t upload
pio device monitor -p COM6 -b 115200
```

## UART com o Nano

A COM6 é o console USB do K210. A segunda UART do K210 usa TX no IO10, ligado ao D0 do Nano via conversor de nível. A configuração usa IO9 como RX conforme o esquema, que também menciona IO11 em outras seções. A demonstração depende apenas da via K210 → Nano.

A UART transmite JSON por linha a 115200 bps, 8N1. A mensagem `heartbeat` sai a cada cinco segundos. Quando há objetos, a mensagem `detection` transmite a classe de maior confiança, com `confidence` de 0 a 100, no máximo uma vez por segundo. A COM4 mostra o que o firmware do Nano retransmitir pelo USB. D0/D1 são compartilhados com o conversor USB do Nano.
