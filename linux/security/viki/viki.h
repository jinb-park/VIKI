#ifndef _SECURITY_VIKI_H
#define _SECURITY_VIKI_H

#include "log.h"

struct viki_guest_ram_region {
    unsigned long start;
    unsigned long end;
};

struct viki_guest_ram {
    struct viki_guest_ram_region regions[32];
    unsigned int num_regions;
};

#endif  /* _SECURITY_VIKI_H */