/*
 * Minimal GRUB module ABI header used when GRUB source headers are not
 * available at build time.  Layouts and prototypes match GRUB 2.12+ / 2.16
 * (including the x86_64-efi GRUB shipped by Arch/CachyOS).
 *
 * If GRUB source headers are available (GRUB_SRC pointing at a configured
 * GRUB source tree), build.sh compiles against the official headers instead.
 */
#ifndef MUXACPI_GRUB_MIN_H
#define MUXACPI_GRUB_MIN_H

typedef unsigned char grub_uint8_t;
typedef unsigned short grub_uint16_t;
typedef unsigned int grub_uint32_t;
typedef unsigned long long grub_uint64_t;
typedef grub_uint64_t grub_size_t;
typedef grub_uint64_t grub_efi_status_t;
typedef grub_uint32_t grub_efi_uint32_t;
typedef int grub_err_t;

#define GRUB_ERR_NONE 0

struct grub_guid {
	grub_uint32_t data1;
	grub_uint16_t data2;
	grub_uint16_t data3;
	grub_uint8_t data4[8];
} __attribute__((aligned(4)));
typedef struct grub_guid grub_guid_t;

struct grub_command;
typedef struct grub_command *grub_command_t;
typedef void *grub_dl_t;
typedef grub_err_t (*grub_command_func_t)(grub_command_t cmd, int argc,
					  char **argv);

#define GRUB_EFI_SUCCESS 0
#define GRUB_EFI_NOT_FOUND \
	((((grub_efi_status_t)1) << (sizeof(grub_efi_status_t) * 8 - 1)) | 14)
#define GRUB_EFI_VARIABLE_NON_VOLATILE     0x00000001u
#define GRUB_EFI_VARIABLE_BOOTSERVICE_ACCESS 0x00000002u
#define GRUB_EFI_VARIABLE_RUNTIME_ACCESS   0x00000004u

int grub_printf(const char *fmt, ...);
void grub_free(void *ptr);
void *grub_malloc(grub_size_t size);
void grub_reboot(void) __attribute__((noreturn));
grub_command_t grub_register_command_prio(const char *name,
					  grub_command_func_t func,
					  const char *summary,
					  const char *description,
					  int prio);
void grub_unregister_command(grub_command_t cmd);
grub_efi_status_t grub_efi_get_variable_with_attributes(
	const char *variable, const grub_guid_t *guid,
	grub_size_t *datasize_out, void **data_out,
	grub_efi_uint32_t *attributes);
grub_err_t grub_efi_set_variable_with_attributes(
	const char *var, const grub_guid_t *guid, void *data,
	grub_size_t datasize, grub_efi_uint32_t attributes);
char *grub_env_get(const char *name);

#define GRUB_MOD_LICENSE(license) \
	static const char grub_module_license[] \
	__attribute__((section(".module_license"), used)) = "LICENSE=" license;

#define GRUB_MOD_INIT(name) \
	static void grub_mod_init(grub_dl_t mod __attribute__((unused))) \
		__attribute__((used)); \
	static void grub_mod_init(grub_dl_t mod __attribute__((unused)))

#define GRUB_MOD_FINI(name) \
	static void grub_mod_fini(void) __attribute__((used)); \
	static void grub_mod_fini(void)

#endif /* MUXACPI_GRUB_MIN_H */
