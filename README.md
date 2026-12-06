# Detector de objetos UNISC

A câmera OV2640 captura quadros de 320 × 240. O K210 executa o Tiny YOLOv2 na KPU e desenha caixas, nomes em português e porcentagens de confiança sobre a imagem no LCD ST7789. O LCD usa SPI0 a 15 MHz, conforme o esquemático do kit.

## Demonstração em sala

Ao ligar, o LCD exibe o menu **Escolha um modelo**. Use o botão 1 (D10) para subir e o botão 2 (D9) para descer. Segure o botão 2 por pelo menos 700 ms e solte para confirmar. Na câmera ou na tela de erro, segure o botão 1 e solte para voltar ao menu.

- **Objetos gerais** usa o Tiny YOLOv2 de 20 classes. Comece por uma garrafa, cadeira ou pessoa. Depois experimente um monitor ou uma TV.
- **Rostos** usa o detector YOLOv2 da Sipeed e marca a posição de rostos no quadro. [Detector de rostos](https://en.wiki.sipeed.com/soft/maixpy/en/course/ai/image/face_detect.html)

O LCD mostra uma tela de carregamento antes da detecção. A imagem continua visível quando não há detecções.

O modelo VOC tem 20 classes, incluindo monitor/TV. Para demonstrar também mouse, teclado, celular e chave, será necessário treinar um detector com essas classes e exportar um modelo compatível com a KPU do K210. A Sipeed fornece um fluxo de treinamento YOLOv2 para essa família. Ao trocar o modelo, ajuste também as classes, âncoras, dimensões e formato de saída em `src/detector.cpp`. [maix_train](https://github.com/sipeed/maix_train)

## Compilar e gravar no Windows

Na raiz do projeto, com PlatformIO disponível no PowerShell, baixe os dois modelos. A compilação incorpora os arquivos ao firmware do K210 e a gravação coloca os pesos na flash da placa. [Modelo de objetos](https://github.com/AiDude-io/CorgiDude/blob/master/models/yolo2/20class.kmodel) · [Modelo de rostos](https://dl.sipeed.com/MAIX/MaixPy/model/face_model_at_0x300000.kfpkg)

```powershell
New-Item -ItemType Directory -Force .pio | Out-Null
curl.exe --fail --location --output .pio/20class.kmodel https://raw.githubusercontent.com/AiDude-io/CorgiDude/master/models/yolo2/20class.kmodel
if ($LASTEXITCODE -ne 0) { throw 'Falha ao baixar o modelo' }
if ((Get-FileHash .pio/20class.kmodel).Hash -ne '2F17FE55978CB3EEAE185F930AA0244D59B9CC4AE23117203F86361FD6BC79EB') {
    throw 'O arquivo do modelo tem um hash diferente do esperado'
}
curl.exe --fail --location --output .pio/face.kfpkg https://dl.sipeed.com/MAIX/MaixPy/model/face_model_at_0x300000.kfpkg
if ($LASTEXITCODE -ne 0) { throw 'Falha ao baixar o modelo de rostos' }
tar -xf .pio/face.kfpkg -C .pio facedetect.kmodel
if ($LASTEXITCODE -ne 0) { throw 'Falha ao extrair o modelo de rostos' }
if ((Get-FileHash .pio/facedetect.kmodel).Hash -ne 'E3C6669F96761E697DE71F8F33116747025BC185C5238F7760E4BDDC0BE23A03') {
    throw 'O modelo de rostos tem um hash diferente do esperado'
}
pio run -e nano -t upload
pio run -e dock -t upload
pio device monitor -p COM6 -b 115200
```

## UART com o Nano

A COM6 é o console USB do K210 e a COM4 é o console USB do Nano. O controle usa o TX do Nano (D1) ligado ao RX do K210 (IO9) pelo conversor de nível. A recepção foi confirmada com essa configuração. O TX do K210 usa IO10. Os pinos D0/D1 são compartilhados com o conversor USB do Nano. A gravação do Nano usa a velocidade de 57600 bps do bootloader clássico.

A UART funciona a 115200 bps, 8N1. O Nano envia uma linha `UNISC HELLO` a cada dois segundos e linhas como `UNISC B1 SHORT` e `UNISC B2 LONG` ao soltar os botões. Quando o K210 reconhece o primeiro evento, o menu informa que o controle está conectado e a COM6 registra `UART Nano -> K210 confirmada`. Ver `UNISC HELLO` apenas na COM4 confirma a transmissão pelo Nano. A mensagem correspondente na COM6 confirma a recepção pelo K210.

O K210 mantém a telemetria JSON com `heartbeat` e, quando há uma detecção, envia a classe de maior confiança em `detection`.
