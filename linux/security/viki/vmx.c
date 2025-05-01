#include <asm/asm.h>
#include <asm/msr.h>
#include <asm/vmx.h>
#include <asm/special_insns.h>
#include <asm/errno.h>
#include <asm/processor.h>
#include <asm/io.h>
#include "vmx.h"
#include "attr.h"
#include <linux/bug.h>

#define EPT_ON  // flag to control EPT

// -------------- VIKI data start ---------------------
static struct vmxon_region g_vmxon_region VIKI_DATA_ALIGNED = {0};
static struct vmcs_region g_vmcs_region VIKI_DATA_ALIGNED = {0};
static unsigned char viki_msr_bitmap[4096] VIKI_DATA_ALIGNED = {0,};

// todo: it's limited to single cpu now. we should support SMP later.
static struct guest_registers gregs VIKI_DATA_ALIGNED = {0};

// ept to isolate VIKI code/data region
struct viki_ept g_pml4 VIKI_DATA_ALIGNED = {0,};
struct viki_ept g_pdpt VIKI_DATA_ALIGNED = {0,};
struct viki_ept g_pd VIKI_DATA_ALIGNED = {0,};
struct viki_ept g_pt_code VIKI_DATA_ALIGNED = {0,};
struct viki_ept g_pt_data VIKI_DATA_ALIGNED = {0,};

// ept to further protect kernel data/code (preallocated ones)
// -- currently, for testing purpose, we only support only one kernel data
struct viki_ept viki_prot_pt VIKI_DATA_ALIGNED = {0,};

// test data
unsigned long viki_test_data VIKI_DATA = 0;
// ------------- VIKI data end ---------------------------

// guest vm stack:
// -- this doesn't need to be protected as is for guest execution
//    so it's not marked as VIKI_DATA_ALIGNED
#define GUEST_STACK_SIZE (1024 * 1024 * 32)
static unsigned char viki_guest_stack[GUEST_STACK_SIZE] __attribute__((aligned(4096))) = {0,};

// declarations
void viki_rest_init(void);
extern char _text[], _end[];
extern char _viki_text_start[], _viki_text_end[];
extern char _viki_data_start[], _viki_data_end[];

// -------------- EPT handling start ---------------------
static inline bool viki_ept_set(unsigned long start_pa, unsigned long end_pa)
{
	unsigned long entry = 0x0;
	unsigned long addr = 0x0;

	unsigned long permission_rwx = 0x7;  // R[0] W[1] X[2]
	unsigned long permission_rx = 0x5;
	unsigned long permission_r = 0x1;
	unsigned long permission_rw = 0x3;
	unsigned long permission_zero = 0x0;
	unsigned long memory_type = 0x0;
	unsigned long page_size_bit = 0x80; // 1 << 7

	unsigned long kernel_start_pa, kernel_end_pa;
	unsigned long viki_start_pa, viki_end_pa;
	int offset, i;

	if ((start_pa % PML4_SIZE != 0) || (end_pa % PML4_SIZE != 0)) {
		viki_log_err("viki: pa is not aligned with PML4_SIZE\n");
		return false;
	}
	if (((end_pa - start_pa) / PML4_SIZE) != 1) {
		viki_log_err("viki: only supports up to 512GB\n");
		return false;
	}

	// we all do identity mapping where gpa == pa

	// ------------------------------------------------
	// 1. PML4 mapping. One PML4 entry is for 512gb
	// ------------------------------------------------
	entry |= permission_rwx;
	entry |= (unsigned long)virt_to_phys(&g_pdpt);
	g_pml4.entries[0].val = entry;

	// ------------------------------------------------
	// 2. PDPT mapping. One entry is for 1gb
	// ------------------------------------------------
	//    first of all, it does RWX identity mapping for 512gb
	for (addr = 0x0, i = 0; addr < PML4_SIZE; addr += PDPT_SIZE, i++) {
		entry = 0x0;
		entry |= addr;  // phy_address setting
		entry |= permission_rwx;
		entry |= page_size_bit;
		g_pdpt.entries[i].val = entry;
		//g_pdpt.entries[i].val = 0x00; // test: it should trigger VM exit reason 48 (EXIT_REASON_EPT_VIOLATION)
	}

	// ------------------------------------------------
	// 3. create a PD table for the current kernel region
	// ------------------------------------------------
	kernel_start_pa = (unsigned long)virt_to_phys(_text);
	kernel_end_pa = (unsigned long)virt_to_phys(_end);
	offset = (int)(kernel_start_pa >> 30);  // get the index at PDPT table

	viki_log_info("viki: kernel_pa: %lx - %lx, index: %d\n", kernel_start_pa, kernel_end_pa, offset);
	if (kernel_end_pa - kernel_start_pa > PDPT_SIZE) {
		viki_log_err("viki: only supports kernel memory up to 1GB\n");
		return false;
	}

	// build a PDPT entry:
	// -- do not set page_size_bit here to have it point to a PD table
	entry = 0x0;
	entry |= (unsigned long)virt_to_phys(&g_pd);
	entry |= permission_rwx;
	g_pdpt.entries[offset].val = entry;

	// build a PD table:
	// -- initialize all PD entries as not table.
	for (addr = (unsigned long)(offset * PDPT_SIZE), i = 0; addr < (unsigned long)((offset + 1) * PDPT_SIZE); addr += PD_SIZE, i++) {
		entry = 0x0;
		entry |= addr;
		entry |= permission_rwx;
		entry |= page_size_bit;
		g_pd.entries[i].val = entry;
	}

	// ------------------------------------------------
	// 4. create a PT table for VIKI code region
	// ------------------------------------------------
	viki_start_pa = (unsigned long)virt_to_phys(_viki_text_start);
	viki_end_pa = (unsigned long)virt_to_phys(_viki_text_end);
	offset = (int)(viki_start_pa >> 21);  // get the index at PT table

	viki_log_info("viki: viki code region: %lx - %lx, index: %d\n", viki_start_pa, viki_end_pa, offset);
	if (viki_end_pa - viki_start_pa > PD_SIZE) {
		viki_log_err("viki: only supports viki code memory up to 2MB\n");
		return false;
	}

	// build a PM entry:
	// -- do not set page_size_bit here to have it point to a PT table
	entry = 0x0;
	entry |= (unsigned long)virt_to_phys(&g_pt_code);
	entry |= permission_rwx;
	g_pd.entries[offset].val = entry;

	// build a PT table:
	// -- initialize PT entries for VIKI code region as no access permission
	// -- it means the guest context is never be able to access VIKI code region.
	for (addr = (unsigned long)(offset * PD_SIZE), i = 0; addr < (unsigned long)((offset + 1) * PD_SIZE); addr += PT_SIZE, i++) {
		entry = 0x0;
		entry |= addr;
		if (addr >= viki_start_pa && addr < viki_end_pa)
			entry |= permission_zero;
		else
			entry |= permission_rwx;
		entry |= page_size_bit;
		g_pt_code.entries[i].val = entry;
	}

	// ------------------------------------------------
	// 5. create a PT table for VIKI data region
	// ------------------------------------------------
	viki_start_pa = (unsigned long)virt_to_phys(_viki_data_start);
	viki_end_pa = (unsigned long)virt_to_phys(_viki_data_end);
	offset = (int)(viki_start_pa >> 21);  // get the index at PT table

	viki_log_info("viki: viki data region: %lx - %lx, index: %d\n", viki_start_pa, viki_end_pa, offset);
	if (viki_end_pa - viki_start_pa > PD_SIZE) {
		viki_log_err("viki: only supports viki data memory up to 2MB\n");
		return false;
	}

	// build a PM entry:
	// -- do not set page_size_bit here to have it point to a PT table
	entry = 0x0;
	entry |= (unsigned long)virt_to_phys(&g_pt_data);
	entry |= permission_rwx;
	g_pd.entries[offset].val = entry;

	// build a PT table:
	// -- initialize PT entries for VIKI data region as read access permission
	// -- it means the guest context is never be able to access VIKI data region.
	for (addr = (unsigned long)(offset * PD_SIZE), i = 0; addr < (unsigned long)((offset + 1) * PD_SIZE); addr += PT_SIZE, i++) {
		entry = 0x0;
		entry |= addr;
		if (addr >= viki_start_pa && addr < viki_end_pa)
			entry |= permission_r;
		else
			entry |= permission_rw;
		entry |= page_size_bit;
		g_pt_data.entries[i].val = entry;
	}

	viki_log_info("viki: viki_ept_set end: %lx - %lx\n", start_pa, end_pa);
	return true;
}

static inline bool viki_protected_ept_set(struct viki_protected_region *region)
{
	unsigned long start_pa = region->start;
	unsigned long end_pa = start_pa + region->size;
	unsigned long permission_rwx = 0x7;
	unsigned long permission_rw = 0x3;
	unsigned long permission_r = 0x1;
	unsigned long page_size_bit = 0x80; // 1 << 7
	unsigned long addr, addr_offset, idx, entry;
	int i;

	// check if this region is already covered by g_pt_data.
	addr = g_pt_data.entries[0].val & 0xfffffffffffff000;

	// covered
	if (start_pa >= addr && end_pa < (addr + PD_SIZE)) {
		addr_offset = (start_pa & 0xfffffffffffff000) - addr;
		idx = addr_offset / PAGE_SIZE;

		BUG_ON(addr_offset % PAGE_SIZE != 0);

		entry = 0x0;
		entry |= (start_pa & 0xfffffffffffff000);
		entry |= permission_r;
		g_pt_data.entries[idx].val = entry;

		viki_log_info("viki: protected data region (covered) %lx - %lx, idx %ld\n", start_pa, end_pa, idx);
	}
	// not covered
	else {
		// find a PT table index for "start_pa"
		idx = (unsigned long)(start_pa >> 21);  // get the index at PT table

		// build a PM entry
		entry = 0x0;
		entry |= (unsigned long)virt_to_phys(&viki_prot_pt);
		entry |= permission_rwx;
		g_pd.entries[idx].val = entry;

		// build a PT table
		for (addr = (unsigned long)(idx * PD_SIZE), i = 0; addr < (unsigned long)((idx + 1) * PD_SIZE); addr += PT_SIZE, i++) {
			entry = 0x0;
			entry |= addr;
			if (start_pa >= addr && end_pa <= (addr + PT_SIZE))
				entry |= permission_r;
			else
				entry |= permission_rw;
			entry |= page_size_bit;
			viki_prot_pt.entries[i].val = entry;
		}

		viki_log_info("viki: protected data region (covered) %lx - %lx, idx %ld\n", start_pa, end_pa, idx);
	}

	return true;
}
// -------------- EPT handling end ---------------------

static inline void viki_test_print_rsp(void)
{
	unsigned long current_rsp = 0;
	asm volatile("mov %%rsp, %[current_rsp]" : [current_rsp]"=r"(current_rsp));
	viki_log_info("viki: current rsp: %lx\n", current_rsp);
}

void VIKI_CODE viki_handle_vmexit(unsigned long reason, struct guest_registers *gr)
{
	if (reason == EXIT_REASON_MSR_READ) {
		unsigned long val = __rdmsr((unsigned int)gr->rcx);
		unsigned int edx = (unsigned int)((val & 0xffffffff00000000) >> 32);
		unsigned int eax = (unsigned int)(val & 0x00000000ffffffff);
		unsigned long rip;

		gr->rdx = edx;
		gr->rax = eax;

		vmwrite(GUEST_RIP, vmreadz(GUEST_RIP) + 2); // rdmsr == 2byte instructions
	}
	else if (reason == EXIT_REASON_MSR_WRITE) {
		// emulation
		native_write_msr((unsigned int)gr->rcx, (unsigned int)gr->rax, (unsigned int)gr->rdx);

		// skip
		vmwrite(GUEST_RIP, vmreadz(GUEST_RIP) + 2);
	}
	else if (reason == EXIT_REASON_CR_ACCESS) {
		// mov %cr3,%r13 (41 0f 20 dd) --> why does this exception happen?
		unsigned int *rip = (unsigned int *)vmreadz(GUEST_RIP);
		unsigned int cr_access_inst = *rip;
		unsigned char *ptr = (unsigned char *)&cr_access_inst;
		unsigned long cr3 = __native_read_cr3();

		// emulation: target register copy
		// mov %cr3,xxx
		if (ptr[0] == 0x41 && ptr[1] == 0x0f && ptr[2] == 0x20 && ptr[3] == 0xdd) {
			gr->r13 = cr3;
			vmwrite(GUEST_RIP, vmreadz(GUEST_RIP) + 4);
		}
		else if (ptr[0] == 0x0f && ptr[1] == 0x20 && ptr[2] == 0xdb) {
			// mov %cr3,%rbx
			gr->rbx = cr3;
			vmwrite(GUEST_RIP, vmreadz(GUEST_RIP) + 3);
		}
		else if (ptr[0] == 0x0f && ptr[1] == 0x22 && ptr[2] == 0xd8) {
			// 0f 22 d8  mov %rax,%cr3
			native_write_cr3(gr->rax);
			vmwrite(GUEST_RIP, vmreadz(GUEST_RIP) + 3);
		}
		else {
			viki_log_info("viki: CR3_ACCESS - not supported!\n");
		}

		// skip instruction
		viki_log_info("viki: after handle CR3_ACCESS: GUEST_RIP %lx, cr3 val: %lx\n", vmreadz(GUEST_RIP), cr3);
	}
	else if (reason == EXIT_REASON_CPUID) {
		// emulation
		unsigned int eax = (unsigned int)gr->rax;
		unsigned int ebx = (unsigned int)gr->rbx;
		unsigned int ecx = (unsigned int)gr->rcx;
		unsigned int edx = (unsigned int)gr->rdx;
	
		native_cpuid(&eax, &ebx, &ecx, &edx);
		gr->rax = eax;
		gr->rbx = ebx;
		gr->rcx = ecx;
		gr->rdx = edx;

		// skip instruction
		vmwrite(GUEST_RIP, vmreadz(GUEST_RIP) + 2);
	}
	else if (reason == EXIT_REASON_EPT_VIOLATION) {
		viki_log_info("viki: ept violation at %lx, rbx: %lx\n", vmreadz(GUEST_RIP), gr->rbx);
		while(1) { ; }
	}
	else {
		viki_log_info("viki: exit reason %ld not supported\n", reason);
	}
}

int VIKI_CODE _vmlaunch(struct guest_registers *gr)
{
	int ret = 0;

	// arg0: rcx
	__asm__ __volatile__(
				// save current host registers
				//"push %%rax;"
				"pushfq;"
				"push %%rcx;"
				"push %%rdx;"
				"push %%rbx;"
				"push %%rbp;"
				"push %%rsi;"
				"push %%rdi;"
				"push %%r8;"
				"push %%r9;"
				"push %%r10;"
				"push %%r11;"
				"push %%r12;"
				"push %%r13;"
				"push %%r14;"
				"push %%r15;"
				//
				 "push %%r15;"     // r15 for scratch register
				 "push %%rdi;"     // push "gr" -- first argument rdi
			     "push $0;"        // for the result
				//
				 "mov $0x6C14, %%r15;"
			     "vmwrite %%rsp, %%r15;"
			     "lea 1f(%%rip), %%rax;"
				 "mov $0x6C16, %%r15;"
			     "vmwrite %%rax, %%r15;"
			     "vmlaunch;"
			     "incq (%%rsp);"  // vmlaunch exits to here when error happens, setting 1 to ret
			     "1:"
				 "xchg %%r15, 8(%%rsp);" // read gr, store r15 the last
				 // save the current registers (rax)
				 "mov %%rax, (%%r15);"
				 "mov %%rbx, 8(%%r15);"
				 "mov %%rcx, 16(%%r15);"
				 "mov %%rdx, 24(%%r15);"
				 "mov %%rdi, 32(%%r15);"
				 "mov %%rsi, 40(%%r15);"
				 "mov %%rbp, 48(%%r15);"
				 "mov %%r8, 56(%%r15);"
				 "mov %%r9, 64(%%r15);"
				 "mov %%r10, 72(%%r15);"
				 "mov %%r11, 80(%%r15);"
				 "mov %%r12, 88(%%r15);"
				 "mov %%r13, 96(%%r15);"
				 "mov %%r14, 104(%%r15);"
				 "mov 8(%%rsp), %%rax;"
				 "mov %%rax, 112(%%r15);"
				 // ------------------------------
				 "pop %%rax;"     // for the result
				 "pop %%rdi;"     // ...
				 "pop %%r15;"
				 // restore the current host registers
			     "pop %%r15;"
			     "pop %%r14;"
			     "pop %%r13;"
			     "pop %%r12;"
			     "pop %%r11;"
				 "pop %%r10;"
				 "pop %%r9;"
				 "pop %%r8;"
				 "pop %%rdi;"
				 "pop %%rsi;"
				 "pop %%rbp;"
				 "pop %%rbx;"
				 "pop %%rdx;"
				 "pop %%rcx;"
				 //"pop %%rax;"
				 "popfq;"
			     : [ret]"=&a"(ret)
			     : 
			     : "memory", "cc", "rbx", "r8", "r9", "r10",
			       "r11", "r12", "r13", "r14", "r15");

	//viki_log_info("[JB] gregs rax-%lx, rbx-%lx, rcx-%lx, rdx-%lx, rdi-%lx\n", gr->rax, gr->rbx, gr->rcx, gr->rdx, gr->rdi);
	return ret;
}

int VIKI_CODE _vmresume(struct guest_registers *gr)
{
	int ret = 0;

	// arg0: rcx
	__asm__ __volatile__(
				// save current host registers
				"pushfq;"
				//"push %%rax;"
				"push %%rcx;"
				"push %%rdx;"
				"push %%rbx;"
				"push %%rbp;"
				"push %%rsi;"
				"push %%rdi;"
				"push %%r8;"
				"push %%r9;"
				"push %%r10;"
				"push %%r11;"
				"push %%r12;"
				"push %%r13;"
				"push %%r14;"
				"push %%r15;"
				//
				 "mov %%rdi, %%r15;"
				 "push %%r15;"     // r15 for scratch register
				 "push %%rdi;"     // push "gr" -- first argument rdi
			     "push $0;"        // for the result
				// set exit address again
				"mov $0x6C14, %%r15;"
			    "vmwrite %%rsp, %%r15;"
			    "lea 1f(%%rip), %%rax;"
				"mov $0x6C16, %%r15;"
			    "vmwrite %%rax, %%r15;"
				"mov %%rdi, %%r15;"  // mov gr again
				// restore the guest registers
				"mov (%%r15), %%rax;"
				"mov 8(%%r15), %%rbx;"
				"mov 16(%%r15), %%rcx;"
				"mov 24(%%r15), %%rdx;"
				"mov 32(%%r15), %%rdi;"
				"mov 40(%%r15), %%rsi;"
				"mov 48(%%r15), %%rbp;"
				"mov 56(%%r15), %%r8;"
				"mov 64(%%r15), %%r9;"
				"mov 72(%%r15), %%r10;"
				"mov 80(%%r15), %%r11;"
				"mov 88(%%r15), %%r12;"
				"mov 96(%%r15), %%r13;"
				"mov 104(%%r15), %%r14;"
				"mov 112(%%r15), %%r15;"
				// -----------------------------
			     "vmresume;"
			     "incq (%%rsp);"  // vmresume exits to here when error happens, setting 1 to ret
			     "1:"
				 "xchg %%r15, 8(%%rsp);" // read gr, store r15 the last
				 // save the current registers (rax)
				 "mov %%rax, (%%r15);"
				 "mov %%rbx, 8(%%r15);"
				 "mov %%rcx, 16(%%r15);"
				 "mov %%rdx, 24(%%r15);"
				 "mov %%rdi, 32(%%r15);"
				 "mov %%rsi, 40(%%r15);"
				 "mov %%rbp, 48(%%r15);"
				 "mov %%r8, 56(%%r15);"
				 "mov %%r9, 64(%%r15);"
				 "mov %%r10, 72(%%r15);"
				 "mov %%r11, 80(%%r15);"
				 "mov %%r12, 88(%%r15);"
				 "mov %%r13, 96(%%r15);"
				 "mov %%r14, 104(%%r15);"
				 "mov 8(%%rsp), %%rax;"
				 "mov %%rax, 112(%%r15);"
				 // ------------------------------
				 "pop %%rax;"     // for the result
				 "pop %%rdi;"     // ...
				 "pop %%r15;"
				 // restore the current host registers
			     "pop %%r15;"
			     "pop %%r14;"
			     "pop %%r13;"
			     "pop %%r12;"
			     "pop %%r11;"
				 "pop %%r10;"
				 "pop %%r9;"
				 "pop %%r8;"
				 "pop %%rdi;"
				 "pop %%rsi;"
				 "pop %%rbp;"
				 "pop %%rbx;"
				 "pop %%rdx;"
				 "pop %%rcx;"
				 //"pop %%rax;"
				 "popfq;"
			     : [ret]"=&a"(ret)
			     : 
			     : "memory", "cc", "rbx", "r8", "r9", "r10",
			       "r11", "r12", "r13", "r14", "r15");

	//viki_log_info("[JB] gregs rax-%lx, rbx-%lx, rcx-%lx, rdx-%lx, rdi-%lx\n", gr->rax, gr->rbx, gr->rcx, gr->rdx, gr->rdi);
	return ret;
}

static inline bool check_vmx_support(void)
{
    int get_vmx_support, vmx_bit;
    __asm__("mov $1, %rax");
    __asm__("cpuid");
    __asm__("mov %%ecx , %0\n\t":"=r" (get_vmx_support));
    vmx_bit = (get_vmx_support >> 5) & 1;
    if (vmx_bit == 1){
        return true;
    }
    else {
        return false;
    }
    return false;
}

static inline bool do_vmxon(void) 
{
    //unsigned long cr0;
	unsigned long cr4;
	unsigned long cr0;
    uint64_t feature_control;
	uint64_t required = 0;
	unsigned long vmxon_phy_region = 0;
	u32 low1 = 0;
    // setting CR4.VMXE[bit 13] = 1
    __asm__ __volatile__("mov %%cr4, %0" : "=r"(cr4) : : "memory");
    cr4 |= X86_CR4_VMXE;
    __asm__ __volatile__("mov %0, %%cr4" : : "r"(cr4) : "memory");

    /*
	 * Configure IA32_FEATURE_CONTROL MSR to allow VMXON:
	 *  Bit 0: Lock bit. If clear, VMXON causes a #GP.
	 *  Bit 2: Enables VMXON outside of SMX operation. If clear, VMXON
	 *    outside of SMX causes a #GP.
	 */
	required = FEATURE_CONTROL_VMXON_ENABLED_OUTSIDE_SMX;
	required |= FEATURE_CONTROL_LOCKED;
	feature_control = __rdmsr1(MSR_IA32_FEATURE_CONTROL);

	if ((feature_control & required) != required) {
		wrmsr(MSR_IA32_FEATURE_CONTROL, feature_control | required, low1);
	}

	/*
	 * Ensure bits in CR0 and CR4 are valid in VMX operation:
	 * - Bit X is 1 in _FIXED0: bit X is fixed to 1 in CRx.
	 * - Bit X is 0 in _FIXED1: bit X is fixed to 0 in CRx.
	 */
	__asm__ __volatile__("mov %%cr0, %0" : "=r"(cr0) : : "memory");
	cr0 &= __rdmsr1(MSR_IA32_VMX_CR0_FIXED1);
	cr0 |= __rdmsr1(MSR_IA32_VMX_CR0_FIXED0);
	__asm__ __volatile__("mov %0, %%cr0" : : "r"(cr0) : "memory");

	__asm__ __volatile__("mov %%cr4, %0" : "=r"(cr4) : : "memory");
	cr4 &= __rdmsr1(MSR_IA32_VMX_CR4_FIXED1);
	cr4 |= __rdmsr1(MSR_IA32_VMX_CR4_FIXED0);
	__asm__ __volatile__("mov %0, %%cr4" : : "r"(cr4) : "memory");

	// allocating 4kib((4096 bytes) of memory for vmxon region
	g_vmxon_region.revision_id = vmcs_revision_id();
	vmxon_phy_region = __pa(&g_vmxon_region);
	if (_vmxon(vmxon_phy_region))
		return false;
	return true;
}

static inline bool alloc_and_set_vmcs(void)
{
	unsigned long vmcs_phy = 0;

    // note: as we assume only one VM, global vmcs region is enough 
	g_vmcs_region.revision_id = vmcs_revision_id();
	vmcs_phy = __pa(&g_vmcs_region);

	//making the vmcs active and current
	if (_vmptrld(vmcs_phy))
		return false;
	return true;
}

static inline unsigned long get_eptp(void)
{
	// EPTP
	// | phy address of PML4 root table | flags (12-bit) |
	unsigned long eptp = 0;
	eptp |= (unsigned long)virt_to_phys(&g_pml4);
	eptp |= (unsigned long)0x6;  // bit[0-2]: memory type: 0x6 is for write-back
	eptp |= (unsigned long)(3 << 3);  // bit[3-5]: the number of translation levels (4 is the most common)
	return eptp;
}

static inline bool init_vmcs_control(void)
{
    void *costum_rip;
	void *costum_rsp;

	// CH A.3.1, Vol 3
	// setting pin based controls, proc based controls, vm exit controls
	// and vm entry controls
	uint32_t pinbased_control0 = __rdmsr1(MSR_IA32_VMX_PINBASED_CTLS);
	uint32_t pinbased_control1 = __rdmsr1(MSR_IA32_VMX_PINBASED_CTLS) >> 32;
	uint32_t procbased_control0 = __rdmsr1(MSR_IA32_VMX_PROCBASED_CTLS);
	uint32_t procbased_control1 = __rdmsr1(MSR_IA32_VMX_PROCBASED_CTLS) >> 32;
	uint32_t procbased_secondary_control0 = __rdmsr1(MSR_IA32_VMX_PROCBASED_CTLS2);
	uint32_t procbased_secondary_control1 = __rdmsr1(MSR_IA32_VMX_PROCBASED_CTLS2) >> 32;
	uint32_t vm_exit_control0 = __rdmsr1(MSR_IA32_VMX_EXIT_CTLS);
	uint32_t vm_exit_control1 = __rdmsr1(MSR_IA32_VMX_EXIT_CTLS) >> 32;
	uint32_t vm_entry_control0 = __rdmsr1(MSR_IA32_VMX_ENTRY_CTLS);
	uint32_t vm_entry_control1 = __rdmsr1(MSR_IA32_VMX_ENTRY_CTLS) >> 32;

	// setting final value to write to control fields
	uint32_t pinbased_control_final = (pinbased_control0 & pinbased_control1);
	uint32_t procbased_control_final = (procbased_control0 & procbased_control1);
	uint32_t procbased_secondary_control_final = (procbased_secondary_control0 & procbased_secondary_control1);
	uint32_t vm_exit_control_final = (vm_exit_control0 & vm_exit_control1);
	uint32_t vm_entry_control_final = (vm_entry_control0 & vm_entry_control1);

	// viki-note: we want guest to directly handle several instructions, to do so, 
	// -- disable RDTSC / TSC_OFFSETTING
	// -- disable cr3 load/store exiting
	// -- enable secondary control and enable rdtscp
	procbased_control_final &= (~CPU_BASED_RDTSC_EXITING);
	procbased_control_final &= (~CPU_BASED_USE_TSC_OFFSETTING);
	procbased_control_final &= (~CPU_BASED_CR3_LOAD_EXITING);
	procbased_control_final &= (~CPU_BASED_CR3_STORE_EXITING);
	procbased_control_final |= CPU_BASED_USE_MSR_BITMAPS;
	procbased_control_final |= CPU_BASED_ACTIVATE_SECONDARY_CONTROLS;

	// viki-note: secondary control
	// -- enable rdtscp
	// -- enable invpcid
	// -- enable xsaves
	procbased_secondary_control_final |= SECONDARY_EXEC_RDTSCP;
	procbased_secondary_control_final |= SECONDARY_EXEC_ENABLE_INVPCID;
	procbased_secondary_control_final |= SECONDARY_EXEC_XSAVES;
#ifdef EPT_ON
	procbased_secondary_control_final |= SECONDARY_EXEC_ENABLE_EPT;
#else
	procbased_secondary_control_final &= (~SECONDARY_EXEC_ENABLE_EPT); // disable EPT
#endif

    // viki-note:
    // -- TDX mandates the use of X2APIC
    // -- todo: is there a security benefit in VIKI virtualizing X2APIC?
    //          roughly thinking, this is not the case, so disable this bit.
    //procbased_secondary_control_final |= SECONDARY_EXEC_VIRTUALIZE_X2APIC_MODE;

	// writing the value to control field
	vmwrite(PIN_BASED_VM_EXEC_CONTROL, pinbased_control_final);
	vmwrite(CPU_BASED_VM_EXEC_CONTROL, procbased_control_final);
	vmwrite(SECONDARY_VM_EXEC_CONTROL, procbased_secondary_control_final);
	vmwrite(VM_EXIT_CONTROLS, vm_exit_control_final);
	vmwrite(VM_ENTRY_CONTROLS, vm_entry_control_final);

	// to ignore the guest exception
	vmwrite(EXCEPTION_BITMAP, 0);

    // viki-todo: we need to support SMP in the future
	vmwrite(VIRTUAL_PROCESSOR_ID, 0);

	vmwrite(VM_EXIT_CONTROLS, __rdmsr1(MSR_IA32_VMX_EXIT_CTLS) |
		VM_EXIT_HOST_ADDR_SPACE_SIZE);

    // viki-note: 
    // we do set VM_ENTRY_IA32E_MODE 
    // since we're not trying to boot VM from scratch (i.e., from real-mode), 
    // rather we're doing a passthrough boot where it's already in the middle of 64-bit boot.
	vmwrite(VM_ENTRY_CONTROLS, __rdmsr1(MSR_IA32_VMX_ENTRY_CTLS) | VM_ENTRY_IA32E_MODE);

	// CH 26.2.2, Vol 3
	// Checks on Host Control Registers and MSRs
	vmwrite(HOST_CR0, get_cr0());
	vmwrite(HOST_CR3, get_cr3());
	vmwrite(HOST_CR4, get_cr4());

	//setting host selectors fields
	vmwrite(HOST_ES_SELECTOR, get_es1());
	vmwrite(HOST_CS_SELECTOR, get_cs1());
	vmwrite(HOST_SS_SELECTOR, get_ss1());
	vmwrite(HOST_DS_SELECTOR, get_ds1());
	vmwrite(HOST_FS_SELECTOR, get_fs1());
	vmwrite(HOST_GS_SELECTOR, get_gs1());
	vmwrite(HOST_TR_SELECTOR, get_tr1());
	vmwrite(HOST_FS_BASE, __rdmsr1(MSR_FS_BASE));
	vmwrite(HOST_GS_BASE, __rdmsr1(MSR_GS_BASE));
	vmwrite(HOST_TR_BASE, get_desc64_base((struct desc64 *)(get_gdt_base1() + get_tr1())));
	vmwrite(HOST_GDTR_BASE, get_gdt_base1());
	vmwrite(HOST_IDTR_BASE, get_idt_base1());
	vmwrite(HOST_IA32_SYSENTER_ESP, __rdmsr1(MSR_IA32_SYSENTER_ESP));
	vmwrite(HOST_IA32_SYSENTER_EIP, __rdmsr1(MSR_IA32_SYSENTER_EIP));
	vmwrite(HOST_IA32_SYSENTER_CS, __rdmsr(MSR_IA32_SYSENTER_CS));

	// CH 26.3, Vol 3
	// setting the guest control area
	vmwrite(GUEST_ES_SELECTOR, vmreadz(HOST_ES_SELECTOR));
	vmwrite(GUEST_CS_SELECTOR, vmreadz(HOST_CS_SELECTOR));
	vmwrite(GUEST_SS_SELECTOR, vmreadz(HOST_SS_SELECTOR));
	vmwrite(GUEST_DS_SELECTOR, vmreadz(HOST_DS_SELECTOR));
	vmwrite(GUEST_FS_SELECTOR, vmreadz(HOST_FS_SELECTOR));
	vmwrite(GUEST_GS_SELECTOR, vmreadz(HOST_GS_SELECTOR));
	vmwrite(GUEST_LDTR_SELECTOR, 0);
	vmwrite(GUEST_TR_SELECTOR, vmreadz(HOST_TR_SELECTOR));
	vmwrite(GUEST_INTR_STATUS, 0);
	vmwrite(GUEST_PML_INDEX, 0);

	vmwrite(VMCS_LINK_POINTER, -1ll);
	vmwrite(GUEST_IA32_DEBUGCTL, 0);
	vmwrite(GUEST_IA32_PAT, vmreadz(HOST_IA32_PAT));
	vmwrite(GUEST_IA32_EFER, vmreadz(HOST_IA32_EFER));
	vmwrite(GUEST_IA32_PERF_GLOBAL_CTRL,
		vmreadz(HOST_IA32_PERF_GLOBAL_CTRL));

	vmwrite(GUEST_ES_LIMIT, -1);
	vmwrite(GUEST_CS_LIMIT, -1);
	vmwrite(GUEST_SS_LIMIT, -1);
	vmwrite(GUEST_DS_LIMIT, -1);
	vmwrite(GUEST_FS_LIMIT, -1);
	vmwrite(GUEST_GS_LIMIT, -1);
	vmwrite(GUEST_LDTR_LIMIT, -1);
	vmwrite(GUEST_TR_LIMIT, 0x67);
	vmwrite(GUEST_GDTR_LIMIT, 0xffff);
	vmwrite(GUEST_IDTR_LIMIT, 0xffff);
	vmwrite(GUEST_ES_AR_BYTES,
		vmreadz(GUEST_ES_SELECTOR) == 0 ? 0x10000 : 0xc093);
	vmwrite(GUEST_CS_AR_BYTES, 0xa09b);
	vmwrite(GUEST_SS_AR_BYTES, 0xc093);
	vmwrite(GUEST_DS_AR_BYTES,
		vmreadz(GUEST_DS_SELECTOR) == 0 ? 0x10000 : 0xc093);
	vmwrite(GUEST_FS_AR_BYTES,
		vmreadz(GUEST_FS_SELECTOR) == 0 ? 0x10000 : 0xc093);
	vmwrite(GUEST_GS_AR_BYTES,
		vmreadz(GUEST_GS_SELECTOR) == 0 ? 0x10000 : 0xc093);
	vmwrite(GUEST_LDTR_AR_BYTES, 0x10000);
	vmwrite(GUEST_TR_AR_BYTES, 0x8b);
	vmwrite(GUEST_INTERRUPTIBILITY_INFO, 0);
	vmwrite(GUEST_ACTIVITY_STATE, 0);
	vmwrite(GUEST_SYSENTER_CS, vmreadz(HOST_IA32_SYSENTER_CS));
	vmwrite(VMX_PREEMPTION_TIMER_VALUE, 0);

	vmwrite(GUEST_CR0, vmreadz(HOST_CR0));
	vmwrite(GUEST_CR3, vmreadz(HOST_CR3));
	vmwrite(GUEST_CR4, vmreadz(HOST_CR4));
	vmwrite(GUEST_ES_BASE, 0);
	vmwrite(GUEST_CS_BASE, 0);
	vmwrite(GUEST_SS_BASE, 0);
	vmwrite(GUEST_DS_BASE, 0);
	vmwrite(GUEST_FS_BASE, vmreadz(HOST_FS_BASE));
	vmwrite(GUEST_GS_BASE, vmreadz(HOST_GS_BASE));
	vmwrite(GUEST_LDTR_BASE, 0);
	vmwrite(GUEST_TR_BASE, vmreadz(HOST_TR_BASE));
	vmwrite(GUEST_GDTR_BASE, vmreadz(HOST_GDTR_BASE));
	vmwrite(GUEST_IDTR_BASE, vmreadz(HOST_IDTR_BASE));
	vmwrite(GUEST_RFLAGS, 2);
	vmwrite(GUEST_SYSENTER_ESP, vmreadz(HOST_IA32_SYSENTER_ESP));
	vmwrite(GUEST_SYSENTER_EIP, vmreadz(HOST_IA32_SYSENTER_EIP));

	// MSR bitmap setting
	vmwrite(MSR_BITMAP, virt_to_phys(viki_msr_bitmap));

	// setting up rip and rsp for guest
    costum_rsp = &viki_guest_stack[GUEST_STACK_SIZE];
    costum_rip = viki_rest_init;
    vmwrite(GUEST_RSP, (uint64_t)costum_rsp);
    vmwrite(GUEST_RIP, (uint64_t)costum_rip);

#ifdef EPT_ON
	vmwrite(EPT_POINTER, get_eptp());
	viki_log_info("viki: ept is on\n");
#else
	viki_log_info("viki: ept is off\n");
#endif

	viki_log_info("viki: before launch: GUEST_RSP: %lx, GUEST_RIP: %lx, GUEST_CR3: %lx\n", vmreadz(GUEST_RSP), vmreadz(GUEST_RIP), vmreadz(GUEST_CR3));
	return true;
}

void VIKI_CODE vm_launch_loop(void)
{
	unsigned long exit_reason;
	unsigned long flags;
	int vmlaunch_status;

	vmlaunch_status = _vmlaunch(&gregs);
	if (vmlaunch_status != 0){
		viki_log_err("viki: vmlaunch error!\n");
		return;
	}
	exit_reason = (unsigned long)vm_exit_reason();	
	viki_handle_vmexit(exit_reason, &gregs);

    viki_log_info("viki: vmlaunch VM exit reason is %lu!\n", exit_reason);
	viki_log_info("viki: after vmlaunch: GUEST_RSP: %lx, GUEST_RIP: %lx\n", vmreadz(GUEST_RSP), vmreadz(GUEST_RIP));
	viki_test_print_rsp();

    // main loop with vmresume
	do {
		vmlaunch_status = _vmresume(&gregs);
		if (vmlaunch_status != 0) {
			viki_log_err("viki: VMRESUME failed!\n");
			break;
		}

		exit_reason = (unsigned long)vm_exit_reason();
		viki_handle_vmexit(exit_reason, &gregs);
        
        //viki_log_info("viki: VM exit reason is %lu!\n", exit_reason);
		//viki_log_info("viki: after vmresume: GUEST_RSP: %lx, GUEST_RIP: %lx\n", vmreadz(GUEST_RSP), vmreadz(GUEST_RIP));
	} while (1);

	return;
}

static inline bool do_vmxoff(void)
{
	asm volatile ("vmxoff\n" : : : "cc");
	return true;
}

bool VIKI_CODE viki_check_env(void)
{
    bool ret = check_vmx_support();
    if (!ret)
        viki_log_err("viki: vmx is not supported\n");
    return ret;
}

bool VIKI_CODE viki_enter(void)
{
    bool ret = do_vmxon();
    if (!ret)
        viki_log_err("viki: vmxon failed\n");
    return ret;
}

bool VIKI_CODE viki_alloc(void)
{
    bool ret = alloc_and_set_vmcs();
    if (!ret)
        viki_log_err("viki: viki_alloc failed\n");
    return ret;
}

bool VIKI_CODE viki_init_ctrl(void)
{
	if (!viki_ept_set(0, PML4_SIZE)) {
		return false;
	}
	if (!init_vmcs_control()) {
        viki_log_err("viki: viki_init_ctrl failed\n");
		return false;
	}
    return true;
}

bool VIKI_CODE arch_viki_protected_data(struct viki_protected_region *region)
{
	return viki_protected_ept_set(region);
}

bool VIKI_CODE viki_run(void)
{
    vm_launch_loop();

    // it reaches here only when something went wrong in vmlaunch or vmresume
    return false;
}

bool VIKI_CODE viki_exit(void)
{
    return do_vmxoff();
}
