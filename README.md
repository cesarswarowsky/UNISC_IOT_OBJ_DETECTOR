# Detector de objetos UNISC

A câmera OV2640 captura quadros de 320 × 240. O K210 executa o Tiny YOLOv2 na KPU e desenha caixas, nomes em português e porcentagens de confiança sobre a imagem no LCD ST7789. O LCD usa SPI0 a 15 MHz, conforme o esquemático do kit.

## Demonstração em sala

Ao ligar, o LCD exibe o **Menu inicial** com **Selecionar modelos**, **Conectar Wi-Fi** e **Câmera ao vivo**. Use o botão 1 (D10) para subir e o botão 2 (D9) para descer. Segure o botão 2 por pelo menos 700 ms e solte para confirmar. Segure o botão 1 e solte para voltar à tela anterior.

A opção **Selecionar modelos** abre a lista de detectores:

- **Objetos gerais** usa o Tiny YOLOv2 de 20 classes. Comece por uma garrafa, cadeira ou pessoa. Depois experimente um monitor ou uma TV.
- **Rostos** usa o detector YOLOv2 da Sipeed e marca a posição de rostos no quadro. [Detector de rostos](https://en.wiki.sipeed.com/soft/maixpy/en/course/ai/image/face_detect.html)

O LCD mostra uma tela de carregamento antes da detecção. A imagem continua visível quando não há detecções. Use **Câmera ao vivo** para enquadrar objetos antes de capturar fotos, com a imagem sem caixas.

## Configurar Wi-Fi

1. Selecione **Conectar Wi-Fi** no menu inicial e confirme com o botão 2 longo. No submenu, confirme **Configurar rede**.
2. Em um celular ou notebook, conecte-se à rede **UNISC-Detector** com a senha de teste **12345678**, exibida no LCD. Se o aparelho avisar que a rede temporária está sem internet, escolha permanecer conectado.
3. Abra **http://192.168.4.1** no navegador. Informe o nome e a senha da rede de destino de 2,4 GHz.
4. Depois de enviar o formulário, acompanhe o LCD. O ponto de acesso temporário é desligado durante o teste. Se a placa receber um IP como cliente, o LCD mostra o endereço e o ESP8285 guarda a rede para as próximas inicializações. Se a conexão falhar, o portal volta com a mesma senha de teste.

Para sair do portal e voltar ao menu, segure o botão 1 e solte. O portal usa o ESP8285 em uma UART dedicada (IO6, IO7 e IO8 para habilitação), enquanto os comandos do Nano continuam na UART de controle. O endereço do portal é aberto manualmente no navegador. [Configuração do ESP8285 no Maix Dock](https://wiki.sipeed.com/soft/maixpy/en/course/network/network_config.html)

Para desligar a conexão atual, selecione **Conectar Wi-Fi → Desconectar Wi-Fi**. O painel web e as capturas pela rede ficam indisponíveis enquanto o rádio está desligado. A câmera e o menu do LCD continuam disponíveis. Para voltar à rede, selecione **Reconectar rede salva** ou reinicie o kit.

## Capturar uma foto pela rede

Depois de conectar o Sipeed ao Wi-Fi, use o IP exibido no LCD. Com o computador na mesma rede, abra **http://IP-DO-SIPEED/**. O painel ativa a prévia da OV2640 no LCD. Enquadre o objeto olhando para a tela do kit e clique em **Capturar foto**. O K210 congela o último quadro exibido e envia esse mesmo quadro ao navegador.

O painel oferece **Salvar foto** e **Voltar ao vivo**. Volte ao vivo, ajuste o enquadramento e só então clique em **Capturar foto** para a próxima imagem. O LCD volta à tela anterior cerca de 15 segundos após o último sinal do painel ou quando você segura o botão 1 e solta. Durante a transferência da imagem, o quadro permanece congelado.

O endereço **http://IP-DO-SIPEED/captura** retorna um BMP RGB565 de 320 × 240 com a imagem original da OV2640. As caixas e os rótulos da detecção são desenhados apenas no LCD.

Para salvar diretamente no Windows, substitua o IP no exemplo:

```powershell
curl.exe --fail --max-time 60 -o captura.bmp http://192.168.1.50/captura
```

**http://IP-DO-SIPEED/status** retorna em JSON a resolução, se há uma captura em andamento e o estado da prévia. A placa atende uma foto por vez e envia a imagem em blocos, intercalando o envio com o controle do Nano. A transferência pode levar mais de dez segundos. O endereço de captura fica acessível aos dispositivos que alcançam a placa na rede local.

## Ferramenta local de coleta e anotação

Com Python 3.10 ou mais recente, execute na raiz do projeto:

```powershell
python ferramenta_treino/app.py --open
```

O aplicativo roda em **http://127.0.0.1:8765**. Informe o IP do K210 e clique em **Ativar prévia**. Enquadre pelo LCD e clique em **Capturar foto**. A foto já fica guardada no computador. Para preparar outra captura, clique em **Voltar ao vivo**.

Selecione uma classe, arraste sobre a foto para marcar cada objeto e clique em **Salvar anotações**. A lista permite revisar fotos anteriores e mudar ou remover as caixas. As contagens mostram quantas fotos e caixas salvas existem por classe. O banco local fica em `ferramenta_treino/.data/capturas.sqlite3`. Use `--data-dir` para gravar em outra pasta e `--port` para escolher outra porta.

**Exportar conjunto VOC** baixa um ZIP com `images/`, `xml/` e `labels.txt`. O exportador usa as fotos anotadas e as classes presentes nelas. Ele conserva os originais de 320 × 240 no banco e gera cópias de 224 × 224 para o fluxo legado da Sipeed, mantendo a proporção com margens e transformando as caixas junto com a imagem. As classes têm nomes legíveis na interface e identificadores ASCII na exportação. O ZIP segue o formato do treinador, que ainda exige uma quantidade mínima de exemplos por classe. [Treinamento local da Sipeed](https://wiki.sipeed.com/soft/maixpy/en/course/ai/train/local.html)

### Instalar um modelo no Sipeed

Conecte o Sipeed à mesma rede do computador. Na ferramenta de treino, abra **Instalar modelo**, informe o IP e o nome para o LCD, escolha o arquivo `modelo-k210.zip` e clique em **Consultar espaço**. No LCD, abra **Selecionar modelos → Gerenciar via Wi-Fi** e informe na página o código exibido. Após a instalação, selecione o modelo pelo menu do LCD.

A flash interna comporta quatro modelos instalados de até 2 MiB cada, além de Objetos gerais e Rostos, que fazem parte do firmware. A instalação mantém uma área temporária para que uma interrupção preserve o modelo anterior. Quando as quatro vagas estão ocupadas, a confirmação oferece apenas modelos instalados com tamanho igual ou maior que o arquivo novo.

Para liberar uma vaga, clique em **Listar modelos instalados**, escolha **Excluir** ao lado do modelo e confirme com o código do LCD. O modelo sai do catálogo e o espaço pode ser reutilizado no próximo envio.

### Treinar um modelo

No Windows, inicie o Docker Desktop no modo de contêineres Linux e abra **Treinar modelo** na ferramenta. Salve anotações suficientes para as classes que aparecerão neste treinamento. O fluxo da Sipeed aceita entre **100 e 2.000 caixas por classe**. Escolha o número de épocas e clique em **Iniciar treinamento**. A primeira execução baixa e prepara a imagem com TensorFlow e nncase. O treino usa a CPU do computador.

A ferramenta acompanha o progresso da execução, mantém um log e oferece os botões **Baixar .kmodel** e **Baixar pacote K210** depois que a conversão termina. O pacote contém o modelo KModel v3, as classes, as âncoras, o relatório e o arquivo `modelo.json` com as dimensões e o pré-processamento de entrada. Os trabalhos ficam dentro da pasta de dados em `treinamentos/`.

O treinamento e a conversão acontecem no computador. Para adicionar o novo modelo ao menu do firmware, ainda é preciso integrar seus parâmetros e o pré-processamento de 320 × 240 para 224 × 224 antes de gravar o K210.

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
