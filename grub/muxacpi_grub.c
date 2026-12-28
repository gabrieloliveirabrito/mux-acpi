/*
 * MUXACPI - native GRUB module (x86_64-efi)
 *
 * Reads and optionally sets the Tongfang/UniWill firmware GPU mode variable
 * (see ../include/mux_protocol.h).  It runs inside GRUB before Linux starts.
 *
 * Installation/boot flow (recomendado):
 *   1. Em grub.cfg (ou custom.cfg), defina o alvo:
 *        set mux_mode=dGPU          # ou MsHybrid, iGPU
 *   2. Carregue e rode o módulo:
 *        insmod muxacpi
 *        muxacpi
 *
 * - Se não houver UEFI, MUX variável ou layout não suportado: segue o boot
 *   sem alterações (fail-open).
 * - Se o modo atual já for igual a mux_mode: segue o boot sem gravar.
 * - Se o modo atual for diferente: grava, verifica e aguarda um reboot manual.
 *   O reinício automático só ocorre com --reboot explícito; no próximo boot o
 *   valor já confere → não grava nem reinicia (sem bootloop).
 * - Qualquer erro: mensagem e segue o boot (nunca trava, nunca faz loop).
 * - Sem mux_mode definido: modo somente-leitura (mostra o estado atual).
 *
 * Uso manual (teste):
 *   muxacpi [--mode=MsHybrid|dGPU|iGPU] [--apply] [--reboot] [--no-reboot]
 *
 * Only exported GRUB symbols are used so the module loads with stock GRUB.
 */
#ifndef MUXACPI_USE_GRUB_HEADERS
#define MUXACPI_USE_GRUB_HEADERS 1
#endif

#if MUXACPI_USE_GRUB_HEADERS
#include <grub/dl.h>
#include <grub/misc.h>
#include <grub/command.h>
#include <grub/efi/efi.h>
#include <grub/efi/api.h>
#else
#include "grub_min.h"
#endif

#include "../include/mux_protocol.h"

#define MUX_OK        0
#define MUX_ABSENT    1
#define MUX_UNSUPPORT 2
#define MUX_ERROR     3

GRUB_MOD_LICENSE("GPLv3+");

static const grub_guid_t uniwill_guid = {
	.data1 = 0x9f33f85c,
	.data2 = 0x13ca,
	.data3 = 0x4fd1,
	.data4 = { 0x9c, 0x4a, 0x96, 0x21, 0x77, 0x22, 0xc5, 0x93 },
};

static const grub_guid_t tpv_guid = {
	.data1 = 0x1c3483d5,
	.data2 = 0x1e7e,
	.data3 = 0x4450,
	.data4 = { 0x98, 0x06, 0xde, 0xde, 0x00, 0x2c, 0x97, 0x4b },
};

struct mux_var {
	const char *label;
	const char *name;
	const grub_guid_t *guid;
	unsigned int offset;
	unsigned long expected_len;
	int optional;
};

static const struct mux_var uniwill_var = {
	.label = MUXACPI_UNIWILL_NAME,
	.name = MUXACPI_UNIWILL_NAME,
	.guid = &uniwill_guid,
	.offset = MUXACPI_UNIWILL_OFFSET,
	.expected_len = MUXACPI_UNIWILL_LENGTH,
	.optional = 0,
};

static const struct mux_var tpv_var = {
	.label = MUXACPI_TPV_NAME,
	.name = MUXACPI_TPV_NAME,
	.guid = &tpv_guid,
	.offset = MUXACPI_TPV_OFFSET,
	.expected_len = MUXACPI_TPV_LENGTH,
	.optional = 1,
};

struct mux_snap {
	const struct mux_var *var;
	int present;
	unsigned long len;
	grub_efi_uint32_t attr;
	unsigned char *data;
};

static int slen(const char *s)
{
	int n = 0;

	while (s[n])
		n++;
	return n;
}

static int scmp(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return (unsigned char)*a - (unsigned char)*b;
}

static int ci_equal(const char *a, const char *b)
{
	while (*a && *b) {
		char ca = *a, cb = *b;

		if (ca >= 'A' && ca <= 'Z')
			ca += 'a' - 'A';
		if (cb >= 'A' && cb <= 'Z')
			cb += 'a' - 'A';
		if (ca != cb)
			return 0;
		a++;
		b++;
	}
	return *a == *b;
}

static int starts_with(const char *s, const char *prefix)
{
	while (*prefix) {
		if (*s != *prefix)
			return 0;
		s++;
		prefix++;
	}
	return 1;
}

static const char *mode_name(unsigned char raw)
{
	switch (raw) {
	case MUXACPI_MODE_IGPU:
		return "iGPU";
	case MUXACPI_MODE_DGPU:
		return "dGPU";
	case MUXACPI_MODE_HYBRID:
		return "MsHybrid";
	default:
		return "unknown";
	}
}

static int mode_valid(unsigned char raw)
{
	return raw == MUXACPI_MODE_IGPU ||
	       raw == MUXACPI_MODE_DGPU ||
	       raw == MUXACPI_MODE_HYBRID;
}

static int parse_mode(const char *name, unsigned char *out)
{
	if (ci_equal(name, "MsHybrid") || ci_equal(name, "hybrid") ||
	    ci_equal(name, "dynamic"))
		*out = MUXACPI_MODE_HYBRID;
	else if (ci_equal(name, "dGPU") || ci_equal(name, "dgpu") ||
		 ci_equal(name, "MsDiscrete") || ci_equal(name, "discrete") ||
		 ci_equal(name, "dedicated"))
		*out = MUXACPI_MODE_DGPU;
	else if (ci_equal(name, "iGPU") || ci_equal(name, "igpu") ||
		 ci_equal(name, "MsIntegrated") ||
		 ci_equal(name, "integrated") || ci_equal(name, "uma"))
		*out = MUXACPI_MODE_IGPU;
	else
		return -1;
	return 0;
}

static void free_snap(struct mux_snap *s)
{
	if (s->data)
		grub_free(s->data);
	s->data = 0;
	s->present = 0;
}

static int read_var(const struct mux_var *var, struct mux_snap *s)
{
	grub_size_t size = 0;
	void *data = 0;
	grub_efi_uint32_t attr = 0;
	grub_efi_status_t st;

	s->var = var;
	s->present = 0;
	s->len = 0;
	s->attr = 0;
	s->data = 0;

	st = grub_efi_get_variable_with_attributes(var->name, var->guid,
						   &size, &data, &attr);
	if (st == GRUB_EFI_NOT_FOUND) {
		if (data)
			grub_free(data);
		if (!var->optional)
			grub_printf("muxacpi: %s not found\n", var->label);
		return MUX_ABSENT;
	}
	if (st != GRUB_EFI_SUCCESS) {
		if (data)
			grub_free(data);
		grub_printf("muxacpi: %s: read failed (status 0x%lx)\n",
			    var->label, (unsigned long)st);
		return MUX_ERROR;
	}
	if (!data || size != var->expected_len) {
		grub_printf("muxacpi: %s: unexpected size %lu (expected %lu); refusing\n",
			    var->label, (unsigned long)size, var->expected_len);
		if (data)
			grub_free(data);
		return MUX_UNSUPPORT;
	}
	if (attr != MUXACPI_VAR_ATTR_EXPECTED) {
		grub_printf("muxacpi: %s: unexpected attributes 0x%x (expected 0x%x); refusing\n",
			    var->label, (unsigned int)attr,
			    MUXACPI_VAR_ATTR_EXPECTED);
		grub_free(data);
		return MUX_UNSUPPORT;
	}

	s->present = 1;
	s->len = (unsigned long)size;
	s->attr = attr;
	s->data = (unsigned char *)data;
	return MUX_OK;
}

static int write_var(const struct mux_var *var, const struct mux_snap *s,
		     unsigned char value)
{
	unsigned char *buf;
	unsigned long i;
	grub_err_t err;

	if (!s->present || !s->data || s->len != var->expected_len)
		return -1;

	buf = (unsigned char *)grub_malloc((grub_size_t)s->len);
	if (!buf) {
		grub_printf("muxacpi: %s: out of memory\n", var->label);
		return -1;
	}
	for (i = 0; i < s->len; i++)
		buf[i] = s->data[i];
	buf[var->offset] = value;

	err = grub_efi_set_variable_with_attributes(var->name, var->guid,
						    buf, (grub_size_t)s->len,
						    s->attr);
	grub_free(buf);
	if (err != GRUB_ERR_NONE) {
		grub_printf("muxacpi: %s: write failed\n", var->label);
		return -1;
	}
	return 0;
}

static int verify_var(const struct mux_var *var, unsigned char expected)
{
	struct mux_snap s;
	int rc;

	rc = read_var(var, &s);
	if (rc != MUX_OK)
		return -1;
	if (!s.present) {
		free_snap(&s);
		return -1;
	}
	if (s.data[var->offset] != expected) {
		grub_printf("muxacpi: %s: readback 0x%x != 0x%x\n",
			    var->label, s.data[var->offset], expected);
		free_snap(&s);
		return -1;
	}
	free_snap(&s);
	return 0;
}

static void print_usage(void)
{
	grub_printf("Usage: muxacpi [--mode=MsHybrid|dGPU|iGPU] [--apply] [--reboot] [--no-reboot]\n");
	grub_printf("  Sem mux_mode no grub.cfg: somente leitura (mostra o estado atual).\n");
	grub_printf("  Com set mux_mode=<modo> no grub.cfg: grava se houver diferença; NÃO reinicia.\n");
	grub_printf("  --apply: permite gravação. --reboot: reinicia na hora, interrompendo o boot.\n");
}

static grub_err_t grub_cmd_muxacpi(grub_command_t cmd __attribute__((unused)),
                                   int argc, char **argv)
{
	const char *mode_str = 0;
	unsigned char target;
	int do_apply = 0, do_reboot = 0;
	int from_env = 0;
	int i;
	struct mux_snap primary, mirror;
	unsigned char cur, mirror_cur;
	int rc;

	for (i = 0; i < argc; i++) {
		const char *a = argv[i];

		if (!scmp(a, "--apply") || !scmp(a, "apply=1")) {
			do_apply = 1;
		} else if (!scmp(a, "--reboot")) {
			do_reboot = 1;
		} else if (!scmp(a, "--no-reboot")) {
			do_reboot = 0;
		} else if (starts_with(a, "--mode=")) {
			mode_str = a + slen("--mode=");
		} else if (!scmp(a, "--mode") && i + 1 < argc) {
			mode_str = argv[++i];
		} else if (starts_with(a, "mode=")) {
			mode_str = a + slen("mode=");
		} else if (!scmp(a, "--help") || !scmp(a, "-h")) {
			print_usage();
			return GRUB_ERR_NONE;
		} else {
			grub_printf("muxacpi: unknown argument '%s'\n", a);
			print_usage();
			return GRUB_ERR_NONE;
		}
	}

	/* Sem --mode: ler o alvo da variável de ambiente do GRUB (grub.cfg).
	 * Ex.: set mux_mode=dGPU   (ou MsHybrid, iGPU)
	 * Quando vem de grub.cfg, grava se houver diferença, sem reiniciar
	 * automaticamente (fail-open, sem bootloop). Use --reboot se quiser. */
	if (!mode_str) {
		char *env_val = grub_env_get("mux_mode");
		if (env_val && *env_val) {
			mode_str = env_val;
			from_env = 1;
		}
	}

	/* Nenhum modo informado: apenas mostra o estado atual e segue o boot. */
	if (!mode_str) {
		primary.data = 0;
		primary.present = 0;
		rc = read_var(&uniwill_var, &primary);
		if (rc == MUX_OK && primary.present) {
			cur = primary.data[uniwill_var.offset];
			grub_printf("muxacpi: current=%s (0x%x); sem mux_mode no grub.cfg\n",
					mode_valid(cur) ? mode_name(cur) : "unknown", cur);
		} else {
			grub_printf("muxacpi: MUX indisponível; seguindo o boot\n");
		}
		free_snap(&primary);
		return GRUB_ERR_NONE;
	}

	if (parse_mode(mode_str, &target)) {
		grub_printf("muxacpi: modo inválido '%s' (use MsHybrid, dGPU ou iGPU)\n",
			    mode_str);
		return GRUB_ERR_NONE;
	}

	/* Vindo do grub.cfg: aplicar (gravar) se houver diferença, mas nunca
	 * reiniciar automaticamente. Um grub_reboot() aqui pode interromper o
	 * boot/menu antes do sistema carregar; por isso o fluxo automático só
	 * grava. Use --reboot explícito quando quiser reiniciar. */
	if (from_env) {
		do_apply = 1;
	}

	primary.data = 0;
	mirror.data = 0;
	primary.present = 0;
	mirror.present = 0;

	rc = read_var(&uniwill_var, &primary);
	if (rc != MUX_OK) {
		grub_printf("muxacpi: %s indisponível/sem suporte; sem alterações\n",
			    uniwill_var.label);
		free_snap(&primary);
		return GRUB_ERR_NONE;
	}

	cur = primary.data[uniwill_var.offset];
	grub_printf("muxacpi: current=%s (0x%x) target=%s (0x%x)\n",
		    mode_name(cur), cur, mode_name(target), target);

	if (!mode_valid(cur)) {
		grub_printf("muxacpi: valor armazenado 0x%x não é um modo conhecido; recusando gravação\n",
			    cur);
		free_snap(&primary);
		return GRUB_ERR_NONE;
	}

	rc = read_var(&tpv_var, &mirror);
	if (rc != MUX_OK && rc != MUX_ABSENT) {
		grub_printf("muxacpi: espelho %s não legível; recusando gravação\n",
			    tpv_var.label);
		free_snap(&primary);
		free_snap(&mirror);
		return GRUB_ERR_NONE;
	}

	if (mirror.present) {
		mirror_cur = mirror.data[tpv_var.offset];
		if (!mode_valid(mirror_cur) || mirror_cur != cur) {
			grub_printf("muxacpi: %s diverge de %s (primário=0x%x espelho=0x%x); "
				    "recusando - resincronize na BIOS setup\n",
				    tpv_var.label, uniwill_var.label, cur, mirror_cur);
			free_snap(&primary);
			free_snap(&mirror);
			return GRUB_ERR_NONE;
		}
		grub_printf("muxacpi: espelho %s presente (0x%x)\n",
			    tpv_var.label, mirror_cur);
	} else {
		grub_printf("muxacpi: espelho %s ausente; usando apenas %s\n",
			    tpv_var.label, uniwill_var.label);
	}

	if (cur == target) {
		grub_printf("muxacpi: já está no modo solicitado; sem gravação, sem reboot\n");
		free_snap(&primary);
		free_snap(&mirror);
		return GRUB_ERR_NONE;
	}

	if (!do_apply) {
		grub_printf("muxacpi: dry-run; passe --apply para gravar (também --reboot para resetar)\n");
		free_snap(&primary);
		free_snap(&mirror);
		return GRUB_ERR_NONE;
	}

	if (write_var(&uniwill_var, &primary, target)) {
		grub_printf("muxacpi: falha ao gravar primário; sem reboot\n");
		free_snap(&primary);
		free_snap(&mirror);
		return GRUB_ERR_NONE;
	}
	if (mirror.present && write_var(&tpv_var, &mirror, target)) {
		grub_printf("muxacpi: gravação do espelho falhou; fazendo rollback do primário\n");
		write_var(&uniwill_var, &primary, cur);
		free_snap(&primary);
		free_snap(&mirror);
		return GRUB_ERR_NONE;
	}

	if (verify_var(&uniwill_var, target) ||
	    (mirror.present && verify_var(&tpv_var, target))) {
		grub_printf("muxacpi: verificação falhou; fazendo rollback\n");
		write_var(&uniwill_var, &primary, cur);
		if (mirror.present)
			write_var(&tpv_var, &mirror, cur);
		free_snap(&primary);
		free_snap(&mirror);
		return GRUB_ERR_NONE;
	}

	if (from_env)
		grub_printf("muxacpi: armazenado %s (0x%x); reboot necessário (não reinicia automaticamente)\n",
			    mode_name(target), target);
	else
		grub_printf("muxacpi: armazenado %s (0x%x); reboot necessário\n",
			    mode_name(target), target);

	free_snap(&primary);
	free_snap(&mirror);

	if (do_reboot) {
		grub_printf("muxacpi: reiniciando para aplicar o modo\n");
		grub_reboot();
	}
	return GRUB_ERR_NONE;
}

static grub_command_t mux_cmd;

GRUB_MOD_INIT(muxacpi)
{
	mux_cmd = grub_register_command_prio(
		"muxacpi", grub_cmd_muxacpi,
		"Read/set firmware GPU mode (MsHybrid|dGPU|iGPU)",
		"muxacpi [--mode=MsHybrid|dGPU|iGPU] [--apply] [--reboot]",
		0);
}

GRUB_MOD_FINI(muxacpi)
{
	if (mux_cmd)
		grub_unregister_command(mux_cmd);
}
