#ifndef _SECURITY_VIKI_VMX_H
#define _SECURITY_VIKI_VMX_H

#include <asm/vmx.h>
#include <asm/msr-index.h>
#include "log.h"

#define EAX_EDX_VAL(val, low, high)	((low) | (high) << 32)
#define EAX_EDX_RET(val, low, high)	"=a" (low), "=d" (high)

struct desc64 {
	uint16_t limit0;
	uint16_t base0;
	unsigned base1:8, s:1, type:4, dpl:2, p:1;
	unsigned limit1:4, avl:1, l:1, db:1, g:1, base2:8;
	uint32_t base3;
	uint32_t zero1;
} __attribute__((packed));

struct vmxon_region {
	unsigned int revision_id;
	unsigned char data[4092];
} __attribute__((packed));

struct vmcs_region {
	unsigned int revision_id;
	unsigned int abort_indicator;
	unsigned char data[4088];
} __attribute__((packed));

// ----- EPT handling start --------
// 8 bytes
struct ept_entry {
	unsigned long val;
} __attribute__((packed));

// 4096 bytes
struct viki_ept {
	struct ept_entry entries[512];
} __attribute__((packed));

// permision[0:2] - 3bits
#define EPT_ENTRY_PERMISSION_SHIFT (0)
#define EPT_ENTRY_PERMISSION_BITS (3)
#define EPT_ENTRY_PERMISSION_MASK ( ((1 << EPT_ENTRY_PERMISSION_BITS) - 1) )

// memory_type[3:5] - 3bits
#define EPT_ENTRY_MEMORY_TYPE_SHIFT (3)
#define EPT_ENTRY_MEMORY_TYPE_BITS (3)
#define EPT_ENTRY_MEMORY_TYPE_MASK ( ( (1 << EPT_ENTRY_MEMORY_TYPE_BITS) - 1) << EPT_ENTRY_MEMORY_TYPE_SHIFT )

// flags1[6:11] - 6bits
//#define EPT_ENTRY_FLAGS1_MASK (0xfc0) 
#define EPT_ENTRY_FLAGS1_SHIFT (6)
#define EPT_ENTRY_FLAGS1_BITS (6)
#define EPT_ENTRY_FLAGS1_MASK ( ( (1 << EPT_ENTRY_FLAGS1_BITS) - 1) << EPT_ENTRY_FLAGS1_SHIFT )

// pfn[12:58] - 47bits
#define EPT_ENTRY_PFN_SHIFT (12)
#define EPT_ENTRY_PFN_BITS (47)
#define EPT_ENTRY_PFN_MASK (0x07FFFFFFFFFFFF000) 
//#define EPT_ENTRY_PFN_MASK ( ( (unsigned long)(1 << EPT_ENTRY_PFN_BITS) - 1) << EPT_ENTRY_PFN_SHIFT )

// flags2[59:63] - 5bits
#define EPT_ENTRY_FLAGS2_SHIFT (59)
#define EPT_ENTRY_FLAGS2_BITS (5)
#define EPT_ENTRY_FLAGS2_MASK (0xF800000000000000)

#define PML4_SIZE ((unsigned long)(1024UL * 1024 * 1024 * 512))  // 512gb
#define PDPT_SIZE ((unsigned long)(1024UL * 1024 * 1024))  // 1gb
#define PD_SIZE ((unsigned long)(1024UL * 1024 * 2))  // 2mb
#define PT_SIZE ((unsigned long)(1024UL * 4))  // 4kb
// ----- EPT handling end --------

static inline unsigned long long notrace __rdmsr1(unsigned int msr)
{
	DECLARE_ARGS(val, low, high);

	asm volatile("1: rdmsr\n"
		     "2:\n"
		     _ASM_EXTABLE_HANDLE(1b, 2b, ex_handler_rdmsr_unsafe)
		     : EAX_EDX_RET(val, low, high) : "c" (msr));

	return EAX_EDX_VAL(val, low, high);
}

// CH 30.3, Vol 3
// VMXON instruction - Enter VMX operation
static inline int _vmxon(uint64_t phys)
{
	uint8_t ret;

	__asm__ __volatile__ ("vmxon %[pa]; setna %[ret]"
		: [ret]"=rm"(ret)
		: [pa]"m"(phys)
		: "cc", "memory");
	return ret;
}

// CH 24.11.2, Vol 3
static inline int vmread(uint64_t encoding, uint64_t *value)
{
	uint64_t tmp;
	uint8_t ret;
	/*
	if (enable_evmcs)
		return evmcs_vmread(encoding, value);
	*/
	__asm__ __volatile__("vmread %[encoding], %[value]; setna %[ret]"
		: [value]"=rm"(tmp), [ret]"=rm"(ret)
		: [encoding]"r"(encoding)
		: "cc", "memory");

	*value = tmp;
	return ret;
}
/*
 * A wrapper around vmread (taken from kvm vmx.c) that ignores errors
 * and returns zero if the vmread instruction fails.
 */
static inline uint64_t vmreadz(uint64_t encoding)
{
	uint64_t value = 0;
	vmread(encoding, &value);
	return value;
}

static inline int vmwrite(uint64_t encoding, uint64_t value)
{
	uint8_t ret;
	__asm__ __volatile__ ("vmwrite %[value], %[encoding]; setna %[ret]"
		: [ret]"=rm"(ret)
		: [value]"rm"(value), [encoding]"r"(encoding)
		: "cc", "memory");

	return ret;
}


// CH 24.2, Vol 3
// getting vmcs revision identifier
static inline uint32_t vmcs_revision_id(void)
{
	return __rdmsr1(MSR_IA32_VMX_BASIC);
}

static inline int _vmptrld(uint64_t vmcs_pa)
{
	uint8_t ret;

	__asm__ __volatile__ ("vmptrld %[pa]; setna %[ret]"
		: [ret]"=rm"(ret)
		: [pa]"m"(vmcs_pa)
		: "cc", "memory");
	return ret;
}

// Ch A.2, Vol 3
// indicate whether any of the default1 controls may be 0
// if return 0, all the default1 controls are reserved and must be 1.
// if return 1,not all the default1 controls are reserved, and
// some (but not necessarily all) may be 0.
static inline unsigned long long default1_controls(void){
	unsigned long long check_default1_controls = (unsigned long long)((__rdmsr1(MSR_IA32_VMX_BASIC) << 55) & 1);
	//printk(KERN_INFO "default1 controls value!---%llu\n", check_default1_controls);
	return check_default1_controls;
}

static inline uint64_t get_desc64_base(const struct desc64 *desc)
{
	return ((uint64_t)desc->base3 << 32) |
		(desc->base0 | ((desc->base1) << 16) | ((desc->base2) << 24));
}

struct guest_registers {
	unsigned long rax;
	unsigned long rbx;
	unsigned long rcx;
	unsigned long rdx;
	unsigned long rdi;
	unsigned long rsi;
	unsigned long rbp;
	unsigned long r8;
	unsigned long r9;
	unsigned long r10;
	unsigned long r11;
	unsigned long r12;
	unsigned long r13;
	unsigned long r14;
	unsigned long r15;
};

static inline uint64_t get_cr0(void)
{
	uint64_t cr0;

	__asm__ __volatile__("mov %%cr0, %[cr0]"
			     : /* output */ [cr0]"=r"(cr0));
	return cr0;
}

static inline uint64_t get_cr3(void)
{
	uint64_t cr3;

	__asm__ __volatile__("mov %%cr3, %[cr3]"
			     : /* output */ [cr3]"=r"(cr3));
	return cr3;
}

static inline uint64_t get_cr4(void)
{
	uint64_t cr4;

	__asm__ __volatile__("mov %%cr4, %[cr4]"
			     : /* output */ [cr4]"=r"(cr4));
	return cr4;
}


static inline uint16_t get_es1(void)
{
	uint16_t es;

	__asm__ __volatile__("mov %%es, %[es]"
			     : /* output */ [es]"=rm"(es));
	return es;
}

static inline uint16_t get_cs1(void)
{
	uint16_t cs;

	__asm__ __volatile__("mov %%cs, %[cs]"
			     : /* output */ [cs]"=rm"(cs));
	return cs;
}

static inline uint16_t get_ss1(void)
{
	uint16_t ss;

	__asm__ __volatile__("mov %%ss, %[ss]"
			     : /* output */ [ss]"=rm"(ss));
	return ss;
}

static inline uint16_t get_ds1(void)
{
	uint16_t ds;

	__asm__ __volatile__("mov %%ds, %[ds]"
			     : /* output */ [ds]"=rm"(ds));
	return ds;
}

static inline uint16_t get_fs1(void)
{
	uint16_t fs;

	__asm__ __volatile__("mov %%fs, %[fs]"
			     : /* output */ [fs]"=rm"(fs));
	return fs;
}

static inline uint16_t get_gs1(void)
{
	uint16_t gs;

	__asm__ __volatile__("mov %%gs, %[gs]"
			     : /* output */ [gs]"=rm"(gs));
	return gs;
}

static inline uint16_t get_tr1(void)
{
	uint16_t tr;

	__asm__ __volatile__("str %[tr]"
			     : /* output */ [tr]"=rm"(tr));
	return tr;
}

static inline uint64_t get_gdt_base1(void)
{
	struct desc_ptr gdt;
	__asm__ __volatile__("sgdt %[gdt]"
			     : /* output */ [gdt]"=m"(gdt));
	return gdt.address;
}

static inline uint64_t get_idt_base1(void)
{
	struct desc_ptr idt;
	__asm__ __volatile__("sidt %[idt]"
			     : /* output */ [idt]"=m"(idt));
	return idt.address;
}

static inline uint32_t vm_exit_reason(void) {
	uint32_t exit_reason = vmreadz(VM_EXIT_REASON);
	exit_reason = exit_reason & 0xffff;
	return exit_reason;
}

#endif  /* _SECURITY_VIKI_VMX_H */