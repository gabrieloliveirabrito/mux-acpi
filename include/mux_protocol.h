/*
 * MUXACPI - shared platform/protocol definitions
 *
 * Target: Tongfang GM6PC5X / Daten Estelar (UniWill-style firmware).
 *
 * GPU mode is stored as one byte in UEFI NVRAM and applied by the BIOS at
 * POST, so a reboot is always required after changing it.  The layout below
 * was verified from the firmware's own writes (HydroControl captures) and
 * from this laptop's UniWillVariable:
 *
 *   mode           UniWillVariable[0x62]   TpvSetup[0x01] (optional mirror)
 *   iGPU only      0x01                     0x01
 *   dGPU only      0x02                     0x02
 *   Dynamic/Hybrid 0x04                     0x04   <- current laptop value
 *
 * UniWillVariable data length is 180 bytes on this firmware.  The layout is
 * NOT applied to any other length: an unknown layout is refused (fail-open).
 */
#ifndef MUXACPI_PROTOCOL_H
#define MUXACPI_PROTOCOL_H

#define MUXACPI_MODE_IGPU   0x01
#define MUXACPI_MODE_DGPU   0x02
#define MUXACPI_MODE_HYBRID 0x04

#define MUXACPI_UNIWILL_NAME      "UniWillVariable"
#define MUXACPI_UNIWILL_OFFSET    0x62
#define MUXACPI_UNIWILL_LENGTH    180
/* 9f33f85c-13ca-4fd1-9c4a-96217722c593, UEFI (little-endian) memory layout */
#define MUXACPI_UNIWILL_GUID \
	0x9f33f85c, 0x13ca, 0x4fd1, 0x9c, 0x4a, 0x96, 0x21, 0x77, 0x22, 0xc5, 0x93

#define MUXACPI_TPV_NAME          "TpvSetup"
#define MUXACPI_TPV_OFFSET        0x01
#define MUXACPI_TPV_LENGTH        11
/* 1c3483d5-1e7e-4450-9806-dede002c974b, UEFI (little-endian) memory layout */
#define MUXACPI_TPV_GUID \
	0x1c3483d5, 0x1e7e, 0x4450, 0x98, 0x06, 0xde, 0xde, 0x00, 0x2c, 0x97, 0x4b

/* Only these attribute bits are accepted before touching the variable. */
#define MUXACPI_VAR_ATTR_EXPECTED 0x00000007u /* NV | BS | RT */

#endif /* MUXACPI_PROTOCOL_H */
