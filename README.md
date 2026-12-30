# ShareScreen

Mostra a tela de um celular Android em outro aparelho, com o menor atraso possível. Quem
transmite é o celular; quem recebe pode ser outro celular ou um computador com Windows ou
Linux.

- **Pela rede**: os dois no mesmo Wi-Fi. O aparelho aparece sozinho na lista de quem recebe.
- **Pelo cabo USB ou pela depuração por Wi-Fi** (computador): com o
  [adb](https://developer.android.com/tools/releases/platform-tools) instalado, ou na mesma pasta
  do programa. Não pede código.
- **30, 60, 90, 120 fps ou livre**, que acompanha a tela. Quando a rede aperta, cai a
  qualidade da imagem e não os quadros.
- O atraso medido de verdade aparece sobre a imagem, ou no título da janela.

## Usar

1. No celular que vai mostrar a tela: **Transmitir**, escolha os quadros por segundo e toque em
   **Transmitir a tela**. Aparece um código de 6 números.
2. No outro aparelho: **Receber**, toque no celular da lista e digite o código.

Se ele não aparecer na lista (há roteadores que isolam os aparelhos), digite o endereço IP que o
celular mostra.

**Cabo USB com um computador:** ligue a depuração USB nas opções do desenvolvedor, conecte o cabo e
autorize o computador na tela do celular.

**Depuração por Wi-Fi com um computador:** nas opções do desenvolvedor, abra *Depuração por Wi-Fi* e
*Parear o dispositivo com um código*. Digite no ShareScreen o endereço e o código dessa tela. Depois
de pareado, conecte com o endereço da tela anterior: a porta é outra.

**Cabo USB entre dois celulares:** ligue a *ancoragem USB* em um deles. O cabo vira uma rede, e o
resto é igual ao Wi-Fi.

Na janela do computador, F11 põe em tela cheia e Esc fecha.

## O atraso

O caminho é: captura, codificador H.264 do aparelho, rede, decodificador e tela. Cada fila no
meio dele foi tirada ou limitada:

- um quadro novo toma o lugar do que ainda não foi mostrado, em vez de esperar atrás dele;
- o codificador espera a rede, em vez de acumular quadros velhos no sistema;
- sem quadros B, com os modos de baixa latência dos codecs e do Wi-Fi;
- no computador, a imagem não espera o vsync.

O número mostrado vai do momento em que o quadro saiu da tela de lá até ser entregue à tela
daqui. Não inclui o tempo do painel acender. Um codificador de celular sozinho costuma levar vários
milissegundos, então 0 ms não é possível. Para chegar o mais perto: cabo USB, ou Wi-Fi de 5 ou
6 GHz com o computador ligado ao roteador por cabo.

## Segurança

Pela rede, a imagem vai cifrada (X25519, Argon2 e XChaCha20-Poly1305, do
[Monocypher](https://monocypher.org)), e só abre com o código, que é novo a cada transmissão e
muda depois de 5 erros. Pelo adb quem protege é o próprio adb.

## Compilar

```bash
./build.sh
```

No Termux gera `dist/ShareScreen.apk`. Num Linux x86-64 gera também o executável do Linux e o do
Windows; para um só, `./build.sh apk`, `linux` ou `windows`. O que falta (SDK, NDK, VApk, FFmpeg) é
baixado para `~/.cache/sharescreen`: cerca de 1 GB na primeira vez. O Termux precisa ser de 64 bits.

O `.apk` é montado pelo [VApk](https://github.com/trindadedev13/vapk) e tem arm64-v8a, armeabi-v7a,
x86_64 e x86. A primeira compilação cria `sharescreen.keystore`: guarde esse arquivo, porque o
Android só atualiza um app assinado com a mesma chave.

| | |
| --- | --- |
| Android | 8 ou mais novo, com Vulkan |
| Windows | 10 ou mais novo, 64 bits, com Vulkan e OpenGL 2.1 |
| Linux | x86-64, glibc 2.38 (Ubuntu 24.04), X11 ou Wayland, com Vulkan e OpenGL 2.1 |

## Código

| Onde | O que tem |
| --- | --- |
| `src/main.c` | a interface, com o [VulkUI](https://github.com/trindadedev13/VulkUI) |
| `src/link.c` | soquetes, aperto de mão e mensagens cifradas |
| `src/serve.c`, `src/receive.c` | os dois lados da conexão |
| `src/discover.c`, `src/adb.c` | acham os aparelhos |
| `src/android.c`, `java/` | captura, codificação e decodificação no Android |
| `src/desktop.c` | decodificação e janela da imagem no computador |

## Limites

Só vídeo, sem som. Um receptor por vez. Computadores só recebem. Telas protegidas pelo Android (bancos,
filmes) aparecem pretas.

## Licença

[GPLv3](LICENSE), a do VulkUI. Os executáveis de computador incluem o decodificador de H.264 do
FFmpeg (LGPL 2.1).
