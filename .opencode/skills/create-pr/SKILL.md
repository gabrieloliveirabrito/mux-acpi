---
name: Create Pull Request
description: Cria uma branch feat/, fix/ ou docs/ com os arquivos alterados do MUXACPI e abre um pull request detalhado para a branch development. Use sempre que o usuário pedir para criar ou abrir um PR/pull request neste projeto.
---

# Criar Pull Request (MUXACPI)

## Regras obrigatórias

- Execute este fluxo **somente** quando o usuário pedir explicitamente para criar ou abrir um PR/pull request.
- O PR deve ter **sempre** `development` como branch base (`--base development`).
- **Nunca** faça checkout, commit, push, merge, rebase ou qualquer alteração em `main`, em `development` ou em outra branch existente sem pedido explícito do usuário.
- Trabalhe somente em uma branch nova, criada a partir da branch atual, com um dos prefixos: `feat/`, `fix/` ou `docs/`.
- Nunca use `git push --force`, nunca descarte alterações locais (`git reset --hard`, `git clean -fd`, `git checkout -- .`, `git restore`) e nunca faça `git stash` sem autorização.
- Se a branch atual não for `development`, pare e pergunte ao usuário antes de criar a branch, para não partir de uma branch errada sem permissão.
- Se não houver alterações ou se houver dúvida sobre quais arquivos pertencem ao PR, liste os arquivos e pergunte antes de commitar.
- Nunca inclua artefatos de build, binários, segredos ou arquivos externos no commit. O `.gitignore` já cobre `*.ko`, `*.mod`, `*.o`, `*.cmd`, `modules.order`, `Module.symvers`, `external/` e `.vscode/`.

## 1. Inspecionar o estado atual

```bash
git branch --show-current
git status --short --untracked-files=all
git diff --stat
git diff --name-only
git diff --cached --stat
```

Confirme que a branch atual é `development`. Verifique se há arquivos gerados, binários ou alterações que não pertencem ao trabalho. Se houver alterações já commitadas em `development` que não deveriam existir, pare e avise o usuário — não reescreva histórico.

## 2. Escolher o tipo e o nome da branch

Classifique o conjunto de alterações:

- `docs/<slug>`: somente documentação (`README.md`, `ARQUIVO_ANALISE.txt`, arquivos em `.opencode/skills/` ou documentação equivalente), sem mudança funcional em código, scripts de build ou módulos.
- `fix/<slug>`: correção de bug, regressão ou comportamento incorreto, sem nova funcionalidade relevante.
- `feat/<slug>`: nova funcionalidade, novo suporte de plataforma ou qualquer combinação que inclua feature (use `feat` quando houver feature + fix + docs).

Regras do `<slug>`:

- Minúsculo, ASCII, kebab-case, curto e descritivo (2 a 5 palavras, no máximo ~50 caracteres).
- Derivado do objetivo principal do PR, sem acentos, espaços ou caracteres especiais.
- Verifique se já existe branch local ou remota:

```bash
git branch --list "<branch>"
git ls-remote --heads origin "<branch>"
```

Se já existir, use um sufixo único (por exemplo `-2`) ou pergunte ao usuário.

Crie a branch nova sem trocar para `main` ou para outra branch existente:

```bash
git switch -c "<branch>"
```

## 3. Revisar, validar e commitar os arquivos alterados

Revise novamente os arquivos que serão incluídos:

```bash
git status --short --untracked-files=all
git diff --stat
```

Valide o que for aplicável ao tipo de alteração, sem alterar firmware, GRUB ou reiniciar a máquina:

```bash
# Módulo Linux (precisa dos headers do kernel em execução, instalados ou em cache)
./test_module.sh build

# Módulo GRUB (x86_64-efi)
make grub

# Sintaxe dos scripts
bash -n test_module.sh grub/build.sh grub/install-grub.sh
```

- Testes de runtime read-only com `sudo ./test_module.sh status` só devem ser executados se o ambiente permitir e o usuário tiver autorizado; eles carregam/descarregam o módulo com `apply=0` e não gravam na NVRAM.
- **Nunca** execute `apply=1`, `auto_reboot=1`, `muxacpi --apply`, `muxacpi --reboot`, `grub/install-grub.sh --install` ou qualquer gravação em variável EFI/NVRAM durante a criação de um PR sem pedido explícito do usuário.
- Nunca carregue `.ko` antigos ou artefatos não rastreados; use apenas o que foi compilado a partir do código atual.
- Registre no corpo do PR apenas os comandos e resultados que foram realmente executados.

Inclua os arquivos alterados que fazem parte do trabalho (inclusive arquivos novos, como documentação, testes e a própria skill quando for o caso) e crie o commit:

```bash
git add <arquivos-alterados>
git diff --cached --stat
git commit -m "<tipo>: <resumo curto>" -m "<corpo opcional com os pontos principais>"
```

Use mensagem de commit convencional alinhada ao prefixo escolhido (`feat:`, `fix:` ou `docs:`). Não faça commit diretamente em `development`, `main` ou outra branch existente.

## 4. Enviar somente a branch nova

```bash
git push -u origin "<branch>"
```

Nunca faça push para `main` ou `development` nesse fluxo.

## 5. Abrir o PR para development

Antes de criar, confirme que `development` existe no remoto e que o PR será aberto contra ela:

```bash
git ls-remote --heads origin development
```

Monte um corpo detalhado em `/tmp/opencode/pr-body.md` contendo:

- **Resumo** do objetivo do PR.
- **Alterações principais** agrupadas por área (protocolo/plataforma, módulo Linux, módulo GRUB, build/scripts, documentação/skill etc.).
- **Como foi validado** com os comandos e testes realmente executados, incluindo limitações do ambiente (por exemplo, ausência de headers do kernel em execução ou falta de root).
- **Segurança e firmware**, quando aplicável: se houve ou não gravação de NVRAM/EFI, reboot ou alteração de GRUB, e quais travas/validações foram preservadas.
- **Observações/riscos** relevantes, se houver.

Crie o PR com `gh`:

```bash
gh pr create \
  --base development \
  --head "<branch>" \
  --title "<tipo>: <título descritivo>" \
  --body-file /tmp/opencode/pr-body.md
```

Se o `gh` não estiver disponível ou autenticado, informe o erro e não tente contornar usando `main` ou outra branch como base.

## 6. Resposta final

Informe ao usuário:

- Tipo e nome da branch criada.
- Hash/resumo do commit.
- URL do PR aberto.
- Que o destino do PR é `development` e que `main`/outras branches não foram alteradas.
- Quais validações foram executadas e qualquer limitação ou risco relevante.
