# MUXACPI — troca segura do modo de GPU (MUX) em firmware Tongfang/UniWill

Este repositório contém duas entregas com a mesma lógica de plataforma:

1. **Módulo Linux (`src/mux_ko.c` → `src/mux_ko.ko`)** — seguro, carregável com `insmod`
   em modo somente-leitura por padrão, com opção explícita de gravar o modo.
2. **Módulo nativo do GRUB (`grub/muxacpi_grub.c` → `grub/muxacpi.mod`)** — executado
   pelo GRUB antes do Linux, com o mesmo protocolo e as mesmas travas.

> **Importante:** o GRUB **não carrega `.ko`**. O módulo de boot é um módulo ELF nativo
> do GRUB (`insmod muxacpi`), compilado contra a ABI do GRUB `x86_64-efi`.

Alvo validado: notebook **Daten Estelar**, placa **Tongfang GM6PC5X**,
BIOS `N.1.02DAT00`, i7-13700H + RTX 4050 (Iris Xe `8086:a7a0` + RTX `10de:28a1`).

---

## 1. Mecanismo real do MUX neste firmware

A análise das 24 tabelas ACPI (`/tmp/opencode/acpi`), dos devices WMI e das
variáveis EFI do notebook confirmou:

- Os GUIDs do MIFS/WMI novo (`B60BFB48-...` e `46C93E13-...`) **não existem** nas
  tabelas ACPI deste firmware.
- O WMI antigo Tongfang (`ABBC0F6F-...`, device `AMW0`, métodos `OEMG`/`IGPS`/`DGPS`)
  existe, mas os métodos `IGPS`/`DGPS` apenas ligam/desligam energia/PCI do dGPU
  (`EC0.DGPS/IGPS`) — não são a seleção persistente de MUX.
- A seleção de MUX é um **byte em NVRAM (variável EFI)**, aplicado pelo BIOS no POST.
  É o mesmo mecanismo documentado e capturado pelos projetos HydroControl e
  open-uniwill-cc:

| Modo                | `UniWillVariable[0x62]` | `TpvSetup[0x01]` (espelho opcional) |
|---------------------|-------------------------|-------------------------------------|
| iGPU only           | `0x01`                  | `0x01`                              |
| dGPU only           | `0x02`                  | `0x02`                              |
| Dynamic / MsHybrid  | `0x04`                  | `0x04`                              |

- Neste notebook:
  - `UniWillVariable` GUID `9f33f85c-13ca-4fd1-9c4a-96217722c593`, dados com
    **180 bytes**, atributos `0x7` (NV+BS+RT), valor atual em `0x62` = **`0x04`**
    (Dynamic/Hybrid).
  - `TpvSetup` GUID `1c3483d5-1e7e-4450-9806-dede002c974b` **não existe**. Por isso o
    módulo usa apenas `UniWillVariable` quando o espelho está ausente; se o espelho
    existir em outro firmware, ele precisa estar presente, consistente e é atualizado
    junto (com rollback em caso de erro).
- O BIOS aplica o byte no POST. Portanto, **trocar o modo sempre exige reboot**; não
  há troca “a quente” pelo Linux.

### Regras de segurança comuns aos dois módulos

- **Fail-open**: sem EFI/runtime, variável ausente, tamanho inesperado, atributos
  inesperados, valor desconhecido, discrepância entre variáveis, erro de escrita ou
  falha de leitura de volta → apenas registra mensagem e **continua o boot**.
- Só grava quando o valor atual é conhecido (`0x01`, `0x02` ou `0x04`), o alvo é
  válido e o valor atual é diferente do alvo.
- Na gravação: copia a variável inteira, altera **somente** o byte do modo, preserva
  os atributos originais, grava, relê para verificar e faz rollback se algo falhar.
- **Sem loop de reboot**: só pede reboot se *esta carga* gravou e verificou uma
  mudança. No boot seguinte o valor já coincide com o alvo → não grava e não reinicia.
- Sem `ioremap()`/MMIO fixo, sem `/proc` gravável, sem acesso a endereço mágico.

---

## 2. Módulo Linux (`src/mux_ko.c`)

### Parâmetros do módulo

| Parâmetro | Padrão | Descrição |
|---|---|---|
| `mode=` | `MsHybrid` | Alvo: `MsHybrid` (ou `dynamic`/`hybrid`), `dGPU` (`discrete`) ou `iGPU` (`integrated`/`uma`) |
| `MsHybrid=1` / `dGPU=1` / `iGPU=1` | `0` | Aliases booleanos de conveniência; mais de um, ou conflito com `mode=`, é recusado |
| `apply=1` | `0` | **0 = somente leitura/dry-run** (seguro para testar). `1` = permitir gravar quando houver diferença |
| `auto_reboot=1` | `0` | Se `apply=1` gravou e verificou a mudança, chama `orderly_reboot()` (`/sbin/reboot`); nunca reinicia se já estava igual ou se falhou |
| `platform=` | `auto` | `auto` ou `tongfang_uniwill` |

O módulo expõe `/proc/mux_state` **somente leitura** (0444) com o estado lido,
o alvo, se houve mudança, e a mensagem/resultado. As mensagens também vão para o
`dmesg` com prefixo `muxacpi:`.

### Compilar

```bash
# Kernel em execução (precisa dos headers correspondentes)
make linux

# Escolhendo versão/headers disponíveis (ex.: este host tem 7.4.0-6-cachyos)
make linux KVER=7.4.0-6-cachyos
make linux KDIR=/usr/src/linux-cachyos
```

O `Makefile` detecta automaticamente se o kernel foi compilado com Clang
(`CONFIG_CC_IS_CLANG=y`) e passa `LLVM=1`. Compilação validada com sucesso contra:
`7.4.0-6-cachyos` (clang 23), `7.3.11-arch1-2` (gcc) e `6.18.68-1-cachyos-lts` (gcc).

> No estado atual deste notebook, o kernel em execução é `7.4.0-2-cachyos`, mas
> `/lib/modules/7.4.0-2-cachyos/build` não existe (os headers instalados são do
> `7.4.0-6-cachyos`, que já está em `/boot` aguardando reboot). Para carregar via
> `insmod` sem instalar nada no sistema, o `test_module.sh` detecta o `vermagic`
> diferente do kernel em execução, procura o pacote
> `/var/cache/pacman/pkg/*headers*<versão>*.pkg.tar.zst` correspondente, extrai
> para `/tmp/muxacpi-headers-<versão>` e recompila contra esses headers. Se o
> pacote não estiver em cache, instale os headers da versão em execução ou
> reinicie no kernel `7.4.0-6-cachyos`. Também é possível passar
> `KVER=7.4.0-2-cachyos KDIR=<caminho-do-build>` explicitamente.

### Testar com `insmod` (seguro)

```bash
# 1) Só compilar (não precisa root)
./test_module.sh build

# 2) Teste read-only: insmod com apply=0, mostra /proc/mux_state e dmesg, rmmod
sudo ./test_module.sh status

# 3) Gravar modo explicitamente (NÃO reinicia; auto_reboot=0)
sudo ./test_module.sh apply iGPU
# ou: sudo ./test_module.sh apply MsHybrid
# ou: sudo ./test_module.sh apply dGPU
```

Saída esperada no teste read-only neste notebook (modo atual = Dynamic):

```text
current_raw: 0x04
current_mode: MsHybrid
target_raw: 0x04
target_mode: MsHybrid
changed: no
write_attempted: no
reboot_requested: no
message: already in requested mode; no write, no reboot
```

### Uso automático no boot via Linux (opcional)

O módulo roda depois do boot do Linux. Para aplicar automaticamente no próximo
boot (sem reiniciar em loop):

```bash
# /etc/modprobe.d/muxacpi.conf
options mux_ko mode=MsHybrid apply=1 auto_reboot=1

# /etc/modules-load.d/muxacpi.conf
mux_ko
```

Copie/instale `src/mux_ko.ko` no diretório de módulos do kernel em uso e rode
`depmod`. Nesse modo, se o firmware já estiver no alvo, nada acontece; se não
estiver, grava, verifica e pede um reboot organizado; no boot seguinte não grava
nem reinicia.

---

## 3. Módulo nativo do GRUB (`grub/muxacpi_grub.c`)

Compila para `grub/muxacpi.mod` (ELF `x86_64-efi`), carregável no GRUB com
`insmod muxacpi`. ABI conferida contra os módulos do GRUB 2.16 instalado
(`2:2.16-1.1`), usando somente símbolos exportados pelo kernel do GRUB:
`grub_efi_get_variable_with_attributes`, `grub_efi_set_variable_with_attributes`,
`grub_malloc`, `grub_free`, `grub_printf`, `grub_reboot`,
`grub_register_command_prio`, `grub_unregister_command`.

### Compilar

```bash
make grub
# ou
./grub/build.sh

# Opcional: compilar contra os headers oficiais de uma árvore GRUB configurada
GRUB_SRC=/caminho/para/grub ./grub/build.sh
```

Sem `GRUB_SRC`, o build usa `grub/grub_min.h` (subconjunto mínimo da ABI do GRUB),
então só precisa de `gcc`/`binutils`. Validado nos dois modos de compilação
(headers mínimos e headers oficiais do GRUB 2.14 configurado).

### Comando no GRUB

O módulo expõe o comando `muxacpi`. Há duas formas de usar:

#### Via grub.cfg (recomendado — automático)

Defina o alvo no `grub.cfg` (ou `custom.cfg`) antes de carregar o módulo:

```grub
set mux_mode=dGPU          # ou MsHybrid, iGPU
if insmod muxacpi; then
  muxacpi
fi
```

Lógica no boot:
- Sem UEFI, sem variável MUX ou layout não suportado → segue o boot (fail-open).
- Modo atual igual a `mux_mode` → segue o boot, sem gravar nem reiniciar.
- Modo atual diferente → grava a variável UEFI e verifica a leitura de volta,
  mas NÃO reinicia automaticamente. No próximo boot o valor já confere → não
  grava nem reinicia (sem bootloop).
- Qualquer erro → segue o boot (nunca trava, nunca faz loop).

Sem `mux_mode` definido, o comando é somente-leitura (mostra o estado atual).

> Por que não há reboot automático: `grub_reboot()` chamado no script do GRUB
> reinicia na hora, antes de você escolher a entrada no menu. O fluxo automático
> grava e deixa o boot seguir; reinicie manualmente quando quiser aplicar. Se
> quiser reboot automático depois do boot do Linux, use o módulo Linux com
> `auto_reboot=1` (com o GRUB em modo somente-leitura, sem `mux_mode`).

#### Uso manual (teste)

```text
muxacpi [--mode=MsHybrid|dGPU|iGPU] [--apply] [--reboot] [--no-reboot]
```

- Sem `--apply`: somente leitura (não grava).
- Com `--apply --reboot`: grava e reinicia apenas após verificação bem-sucedida.
  Como o reboot acontece na hora, use `--reboot` apenas se quiser interromper o
  boot atual; no fluxo automático ele não é usado.

### Instalação no GRUB

Fluxo manual (recomendado revisar antes):

1. Compile: `make grub` → `grub/muxacpi.mod`.
2. Copie para o diretório de módulos do GRUB, ex.: `/boot/grub/x86_64-efi/muxacpi.mod`.
3. Em `/boot/grub/custom.cfg` (lido pelo `grub.cfg` padrão via `/etc/grub.d/41_custom`):

```grub
# >>> MUXACPI >>>
set mux_mode=MsHybrid
if insmod muxacpi; then
  muxacpi
fi
# <<< MUXACPI <<<
```

O `if insmod ...` evita quebrar o boot se o módulo não estiver disponível (ex.:
Secure Boot recusando módulo não assinado). Para testar primeiro em modo
read-only, não defina `mux_mode` ou use `muxacpi --mode=MsHybrid` (sem
`--apply`).

Há um instalador auxiliar com backup e bloco gerenciado:

```bash
./grub/install-grub.sh --print                 # mostra o que será feito
sudo ./grub/install-grub.sh --install          # instala com modo padrão (MsHybrid)
sudo ./grub/install-grub.sh --install --mode dGPU   # instala com modo dGPU
sudo ./grub/install-grub.sh --uninstall
```

O instalador escreve `set mux_mode=<MODO>` no `custom.cfg` e chama `muxacpi`
sem argumentos; o módulo lê a variável do ambiente do GRUB e grava
automaticamente somente se houver diferença, sem reiniciar. No primeiro boot
ele grava e continua; reinicie novamente para o POST aplicar o novo modo.

#### Hook GRUB (preserva entradas após GRUB Customizer)

O GRUB Customizer regenera o `grub.cfg` e seus scripts proxificados a cada
salvamento, o que apaga as linhas MUX editadas manualmente. Para evitar isso,
o instalador também cria `/etc/grub.d/41_muxacpi`, um hook que emite as
entradas de troca de modo (`Modo Híbrido`, `GPU Dedicada`, `GPU Integrada`)
em todo `grub-mkconfig`. Como esse arquivo não é gerenciado pelo GRUB
Customizer, as entradas sobrevivem às atualizações.

```bash
sudo ./grub/install-grub.sh --install          # instala também o hook
sudo grub-mkconfig -o /boot/grub/grub.cfg       # regenera com as entradas MUX
```

O hook é fail-open: se `muxacpi.mod` não estiver instalado, não emite nada e
o boot segue normalmente. Para remover tudo (módulo, bloco e hook):

```bash
sudo ./grub/install-grub.sh --uninstall
```

Observações:
- O caminho padrão é `/boot/grub`; use `GRUB_PREFIX=...` se o seu prefixo for outro.
- Em Secure Boot com verificação de módulos GRUB, o `muxacpi.mod` precisa estar
  embutido/assinado conforme o esquema da sua distro (ou use a variante via módulo
  Linux depois do boot).
- Como o BIOS aplica o byte no POST, o novo modo só vale depois de um reboot.
  O fluxo do GRUB grava sem reiniciar (para não interromper a seleção); depois
  de um boot em que ele gravou, reinicie mais uma vez para o POST aplicar.

### Recuperação

Se após o reboot o sistema não subir com tela/desktop (ex.: modo dGPU/iGPU
incompatível com configuração do sistema), entre na **BIOS Setup** no power-on e
volte o modo de gráficos para **Dynamic/Hybrid** (ou para o modo desejado). O BIOS
grava as mesmas variáveis e não depende do Linux/GRUB. O `muxacpi` nunca grava se
os valores/estrutura não forem exatamente os conhecidos.

---

## 4. Estrutura do repositório

```text
include/mux_protocol.h     GUIDs, offsets, tamanhos e valores do protocolo Tongfang/UniWill
src/mux_ko.c               módulo Linux seguro (fail-open, dry-run por padrão)
src/Makefile               build out-of-tree do módulo Linux
Makefile                   make [all|linux|grub|test|clean]
test_module.sh             teste seguro via insmod/rmmod
grub/muxacpi_grub.c        módulo nativo GRUB (comando muxacpi)
grub/grub_min.h            ABI mínima do GRUB para build sem árvore de fontes
grub/build.sh              build do muxacpi.mod (x86_64-efi)
grub/install-grub.sh       instalação/desinstalação assistida no GRUB
ARQUIVO_ANALISE.txt        resumo da auditoria técnica e decisões
external/acpica/           clone ACPICA legado não utilizado pelo build atual
```

## 5. Estender para outros firmwares

1. Adicione ao `include/mux_protocol.h` os novos GUIDs/offsets/tamanhos/valores
   (sem reutilizar offsets sem validação).
2. Em `src/mux_ko.c`, adicione um descritor de plataforma (por exemplo
   `struct mux_var_desc` para as variáveis) e uma função de aplicação que valide
   **tamanho exato + atributos + valor atual conhecido + espelhos**, grave com
   rollback e relê para verificar; registre em `platform_selected()`.
3. Em `grub/muxacpi_grub.c`, replique a mesma validação no comando GRUB.
4. Mantenha sempre o comportamento fail-open e nunca peça reboot sem gravação
   verificada (evita loop).

Para o MIFS WMI mais novo (GUIDs `B60BFB48-...` / `46C93E13-...`), que não existe
neste GM6PC5X, seria uma plataforma adicional via chamada WMI no kernel (e não há
equivalente direto no GRUB sem driver UEFI/ACPI próprio).
