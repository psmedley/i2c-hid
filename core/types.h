/* Minimal portable types - C89, Open Watcom friendly (no stdint). */
#ifndef I2C_TYPES_H
#define I2C_TYPES_H
typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned long  u32;   /* 32 bits on OS/2 (OW) and on our test host check below */
#endif
