#ifndef _SECURITY_VIKI_ATTR_H
#define _SECURITY_VIKI_ATTR_H

#define VIKI_DATA __attribute__((section(".bss.viki")))
#define VIKI_DATA_ALIGNED __attribute__((section(".bss.viki"))) __attribute__((aligned(4096)))

#define VIKI_CODE __attribute__((section(".text.viki"))) 

#endif