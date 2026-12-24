/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * The codes of types (LLD-04.1 §2.1): BeOS's values, as Haiku's header has them. A code of four
 * capital letters or with an underscore belongs to the system; all others are the programs' own.
 */
#ifndef _TYPE_CONSTANTS_H
#define _TYPE_CONSTANTS_H

enum {
	B_AFFINE_TRANSFORM_TYPE = 0x414d5458,      /* 'AMTX' */
	B_ALIGNMENT_TYPE = 0x414c474e,             /* 'ALGN' */
	B_ANY_TYPE = 0x414e5954,                   /* 'ANYT' */
	B_ASCII_TYPE = 0x54455854,                 /* 'TEXT' */
	B_ATOM_TYPE = 0x41544f4d,                  /* 'ATOM' */
	B_ATOMREF_TYPE = 0x41544d52,               /* 'ATMR' */
	B_BOOL_TYPE = 0x424f4f4c,                  /* 'BOOL' */
	B_CHAR_TYPE = 0x43484152,                  /* 'CHAR' */
	B_COLOR_8_BIT_TYPE = 0x434c5242,           /* 'CLRB' */
	B_DOUBLE_TYPE = 0x44424c45,                /* 'DBLE' */
	B_FLOAT_TYPE = 0x464c4f54,                 /* 'FLOT' */
	B_GRAYSCALE_8_BIT_TYPE = 0x47525942,       /* 'GRYB' */
	B_HANDLE_TYPE = 0x484e444c,                /* 'HNDL': a kernel object's */
	B_INT16_TYPE = 0x53485254,                 /* 'SHRT' */
	B_INT32_TYPE = 0x4c4f4e47,                 /* 'LONG' */
	B_INT64_TYPE = 0x4c4c4e47,                 /* 'LLNG' */
	B_INT8_TYPE = 0x42595445,                  /* 'BYTE' */
	B_LARGE_ICON_TYPE = 0x49434f4e,            /* 'ICON' */
	B_MEDIA_PARAMETER_GROUP_TYPE = 0x424d4347, /* 'BMCG' */
	B_MEDIA_PARAMETER_TYPE = 0x424d4354,       /* 'BMCT' */
	B_MEDIA_PARAMETER_WEB_TYPE = 0x424d4357,   /* 'BMCW' */
	B_MESSAGE_TYPE = 0x4d534747,               /* 'MSGG' */
	B_MESSENGER_TYPE = 0x4d534e47,             /* 'MSNG' */
	B_MIME_TYPE = 0x4d494d45,                  /* 'MIME' */
	B_MINI_ICON_TYPE = 0x4d49434e,             /* 'MICN' */
	B_MONOCHROME_1_BIT_TYPE = 0x4d4e4f42,      /* 'MNOB' */
	B_NETWORK_ADDRESS_TYPE = 0x4e574144,       /* 'NWAD' */
	B_NODE_REF_TYPE = 0x4e524546,              /* 'NREF' */
	B_OBJECT_TYPE = 0x4f505452,                /* 'OPTR' */
	B_OFF_T_TYPE = 0x4f464654,                 /* 'OFFT' */
	B_PATTERN_TYPE = 0x5041544e,               /* 'PATN' */
	B_POINTER_TYPE = 0x504e5452,               /* 'PNTR' */
	B_POINT_TYPE = 0x42504e54,                 /* 'BPNT' */
	B_PROPERTY_INFO_TYPE = 0x53435444,         /* 'SCTD' */
	B_RAW_TYPE = 0x52415754,                   /* 'RAWT' */
	B_RECT_TYPE = 0x52454354,                  /* 'RECT' */
	B_REF_TYPE = 0x52524546,                   /* 'RREF' */
	B_RGB_32_BIT_TYPE = 0x52474242,            /* 'RGBB' */
	B_RGB_COLOR_TYPE = 0x52474243,             /* 'RGBC' */
	B_SIZE_TYPE = 0x53495a45,                  /* 'SIZE' */
	B_SIZE_T_TYPE = 0x53495a54,                /* 'SIZT' */
	B_SSIZE_T_TYPE = 0x53535a54,               /* 'SSZT' */
	B_STRING_TYPE = 0x43535452,                /* 'CSTR' */
	B_STRING_LIST_TYPE = 0x5354524c,           /* 'STRL' */
	B_TIME_TYPE = 0x54494d45,                  /* 'TIME' */
	B_UINT16_TYPE = 0x55534854,                /* 'USHT' */
	B_UINT32_TYPE = 0x554c4e47,                /* 'ULNG' */
	B_UINT64_TYPE = 0x554c4c47,                /* 'ULLG' */
	B_UINT8_TYPE = 0x55425954,                 /* 'UBYT' */
	B_VECTOR_ICON_TYPE = 0x5649434e,           /* 'VICN' */
	B_XATTR_TYPE = 0x58415452,                 /* 'XATR' */
	B_MIME_STRING_TYPE = 0x4d494d53            /* 'MIMS' */
};

#endif /* _TYPE_CONSTANTS_H */
