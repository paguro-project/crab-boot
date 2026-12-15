# crab-boot

Bootloader do projeto **Paguro** para Macs Apple Silicon (alvo inicial: MacBook Air M1, `MacBookAir10,1` / `j313`), escrito do zero.

O objetivo final é receber o controle do iBoot, preparar o hardware e o device tree e carregar um kernel Linux, que por sua vez hospeda o XNU (ver `docs/` no repositório principal do Paguro).

## Estado

| Marco | Descrição | Estado |
|---|---|---|
| **M0** | Console de texto no framebuffer do iBoot, dump de `boot_args`, CPU e raiz do ADT, vetores de exceção | Testado no QEMU, **falta testar no M1** |
| M1 | Dump completo do ADT (árvore, `/chosen`, `/cpus`, memory map) | — |
| M2 | Linux mainline com 1 CPU, `simpledrm` e initramfs | — |
| M3 | SMP (spin-table) e inicialização dos cores Apple | — |
| M4 | PCIe/Wi-Fi, USB-C | — |
| M5 | Estágio 2 carregado do NVMe | — |
| M6 | Carve-out e carga do XNU hospedado | — |

## Regra de sala limpa

Este projeto **não usa, não lê e não deriva código do m1n1 nem do U-Boot do Asahi**, cujos mantenedores proíbem o uso de ferramentas de IA. Fontes permitidas:

- kernel Linux mainline: device trees `arch/arm64/boot/dts/apple/`, drivers, `Documentation/arch/arm64/booting.rst`;
- código aberto da Apple (XNU, APSL): `pexpert/pexpert/arm64/boot.h`, `pexpert/pexpert/device_tree.h`, `pexpert/gen/device_tree.c`, `osfmk/arm64/start.s`;
- ARM Architecture Reference Manual;
- observação direta do hardware.

Toda informação de hardware usada no código deve citar a fonte num comentário.

## Build

Requisitos (macOS):

```sh
brew install llvm lld
```

```sh
make            # gera build/crab-boot.bin e roda as verificações da imagem
make test       # roda no QEMU (brew install qemu) e salva build/qemu-*.png
make install-cmd  # mostra o comando kmutil
```

A verificação (`make check`) garante que:

- só existem relocações `R_AARCH64_RELATIVE`, as únicas que `start.S` aplica;
- `_start` está no offset 0, que é o entry point passado ao `kmutil`;
- os vetores de exceção estão alinhados a 2 KiB.

## Instalação no Mac

Ver [`docs/INSTALL.md`](docs/INSTALL.md).

## Como funciona (M0)

1. O iBoot salta para o offset 0 da imagem em EL2, com a MMU desligada e `x0` = endereço físico de `boot_args` (formato do XNU).
2. `start.S` aplica as próprias relocações: a imagem é PIE linkada em 0, e o endereço de carga é desconhecido. Depois zera a BSS, monta a pilha e instala os vetores.
3. `main.c` lê o framebuffer de `boot_args.Video`, sobe o console de texto (fonte 8x16 do Linux, escala 2x em telas ≥ 1920 px) e imprime o estado recebido.
4. Exceções mostram ESR/ELR/FAR/SPSR, os registradores e o offset do ELR na imagem. Use `llvm-addr2line -e build/crab-boot.elf <offset>`.

Com a MMU desligada, toda a memória é Device: o código é compilado com `-mstrict-align` e `-mgeneral-regs-only`, e o console não faz scroll (volta ao topo).

## Estrutura

```
src/start.S       entrada, auto-relocação, vetores de exceção
src/linker.ld     layout (PIE em 0, BSS e pilha dentro da imagem)
src/main.c        M0: dump de boot_args/CPU/ADT, tratador de exceção
src/boot_args.h   struct boot_args (XNU)
src/adt.[ch]      leitura do Apple Device Tree
src/console.[ch]  console de texto no framebuffer
src/printf.[ch]   vsnprintf mínimo
src/font_8x16.c   fonte VGA 8x16 (do Linux, GPL-2.0)
tests/qemu/       teste emulado com handoff sintético
```

## Licença

GPL-2.0. Ver [`LICENSE`](LICENSE).
