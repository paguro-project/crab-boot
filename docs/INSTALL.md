# Instalação do crab-boot no MacBook Air M1

> **Atenção:** estes passos alteram o particionamento do SSD e a política de segurança de um volume. O macOS principal não é modificado, mas **faça backup (Time Machine) antes de começar**. Nada aqui foi testado ainda em hardware: o M0 é justamente o primeiro teste.

## Visão geral

Os Macs Apple Silicon só dão boot em código próprio por meio de uma **instalação de macOS secundária** em **Permissive Security**, cujo kernel é substituído por um "custom boot object" instalado com `kmutil configure-boot`. O iBoot dessa instalação carrega o nosso binário no lugar do kernel do macOS.

```
SSD
├── MacHD (macOS principal)       ← intocado, Full Security
└── CrabBoot (macOS secundário)   ← Permissive Security + crab-boot.bin
```

## 0. Pré-requisitos

| Item | Situação no seu Mac (15/12/2026) |
|---|---|
| Espaço livre para a partição | **Só ~15 GB livres**: é preciso liberar espaço. Uma instalação de macOS 27 precisa de uns 30–40 GB |
| macOS | 27.2.1 |
| Backup | Fazer antes do passo 1 |
| Usuário administrador | Necessário para autorizar a mudança de política |

Quando houver um instalador próprio (marco futuro), a partição poderá ser um "stub" de poucos GB. Por enquanto, usamos uma instalação completa feita pelo instalador da Apple.

## 1. Criar a partição

1. Abra o **Utilitário de Disco** → menu **Visualizar → Mostrar Todos os Dispositivos**.
2. Selecione o dispositivo físico (o SSD da Apple, não o volume) → **Particionar**.
3. Clique em **+** → **Adicionar Partição** (não "Adicionar Volume"). Formato **APFS**, nome **CrabBoot**, tamanho **40 GB**.
4. Aplique. O contêiner do macOS principal é redimensionado sem apagar dados.

Tem que ser uma **partição (contêiner APFS) separada**, não um volume dentro do contêiner do macOS principal.

## 2. Instalar o macOS na partição

```sh
softwareupdate --list-full-installers
softwareupdate --fetch-full-installer --full-installer-version 27.2.1
```

Abra o instalador baixado em `/Applications`, escolha o disco **CrabBoot** e conclua a instalação e o Assistente de Configuração (crie um usuário administrador; não é preciso entrar com Apple ID).

## 3. Gerar o binário

No macOS principal:

```sh
cd crab-boot
make
make test        # opcional: confere no QEMU
```

Copie `build/crab-boot.bin` para um **pendrive** (APFS ou FAT32). No recoveryOS é o caminho mais simples, porque os volumes de dados podem estar bloqueados pelo FileVault.

## 4. Entrar no recoveryOS (1TR)

1. Desligue o Mac.
2. Mantenha o botão de energia pressionado até aparecer **"Carregando opções de inicialização"**.
3. Escolha **Opções** → **Continuar**, selecione um usuário administrador e digite a senha.
4. Menu **Utilitários → Terminal**.

## 5. Permissive Security no volume CrabBoot

Descubra o Volume Group UUID da instalação CrabBoot:

```sh
diskutil apfs listVolumeGroups
```

Mude a política **apenas desse volume**:

```sh
bputil -n -v <UUID-do-grupo-CrabBoot>
bputil -d -v <UUID-do-grupo-CrabBoot>     # conferir: deve indicar Permissive Security
```

O `bputil` vai pedir usuário e senha de um administrador.

> Se o `kmutil` do passo 6 recusar a política, uma alternativa é ajustar pelo **Utilitário de Segurança da Inicialização** (menu Utilitários) para Segurança Reduzida no volume CrabBoot e, no Terminal, rodar `csrutil disable` escolhendo o CrabBoot. Anote a mensagem de erro para ajustarmos este guia.

## 6. Instalar o crab-boot

```sh
kmutil configure-boot \
    -c /Volumes/<pendrive>/crab-boot.bin \
    --raw --entry-point 0 --lowest-virtual-address 0 \
    -v /Volumes/CrabBoot
```

Os valores `0`/`0` vêm do formato da imagem: ela é independente de posição e a entrada é o primeiro byte. Se o `kmutil` ou o iBoot rejeitarem o valor 0, anote a mensagem: a imagem aceita qualquer par consistente, e ajustamos o Makefile.

## 7. Dar boot

1. Desligue o Mac.
2. Mantenha o botão de energia pressionado até as opções de inicialização.
3. Escolha **CrabBoot**.

**Resultado esperado (M0):** a tela fica preta e mostra, em texto branco:

- `crab-boot <versão> - M0`;
- o estado da CPU (EL, MIDR, SCTLR, HCR, CNTFRQ) e o endereço de carga;
- os campos de `boot_args` (memória, framebuffer, ADT, cmdline);
- as propriedades e os filhos da raiz do ADT;
- `M0 done. Hold the power button to shut down.`

**Tire uma foto da tela.** Ela é o dado de entrada do próximo marco.

Outros resultados possíveis, todos úteis:

| O que aparece | Interpretação provável |
|---|---|
| Logo da Apple parado | O iBoot não saltou para o binário, ou o código parou antes do console (por exemplo, relocação inválida) |
| Tela preta sem texto | O console não subiu (formato do framebuffer diferente de 32 bpp) ou o endereço do framebuffer está errado |
| `*** EXCEPTION ...` | O código rodou e falhou num ponto conhecido: a foto mostra ESR/ELR/FAR e o offset para `llvm-addr2line` |
| Volta para o boot picker ou reinicia | O iBoot rejeitou o objeto (assinatura, formato ou política) |

## 8. Voltar ao macOS

Desligue com o botão de energia (segure ~10 s), ligue segurando o botão e escolha **MacHD**. O disco de inicialização padrão continua sendo o macOS principal.

## Atualizar o binário

Repita os passos 3, 4 e 6. Cada atualização exige passar pelo 1TR até o marco M5 (estágio 2 carregado do NVMe).

## Desfazer

- **Remover o crab-boot:** no Utilitário de Segurança da Inicialização, volte o CrabBoot para **Segurança Total**, ou rode `bputil -f -v <UUID>`.
- **Remover tudo:** apague a partição CrabBoot no Utilitário de Disco e expanda o contêiner do macOS principal.
