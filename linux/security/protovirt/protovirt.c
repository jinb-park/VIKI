#include <linux/init.h>
#include <linux/module.h>
#include <linux/const.h>
#include <linux/errno.h>
#include <linux/fs.h>   /* Needed for KERN_INFO */
#include <linux/types.h>
#include <linux/errno.h>
#include <linux/fcntl.h>
#include <linux/init.h>
#include <linux/poll.h>
#include <linux/smp.h>
#include <linux/major.h>
#include <linux/fs.h>
#include <linux/device.h>
#include <linux/cpu.h>
#include <linux/notifier.h>
#include <linux/uaccess.h>
#include <linux/gfp.h>
#include <linux/slab.h>
#include <asm/asm.h>
#include <asm/msr.h>
#include <asm/vmx.h>
#include <asm/special_insns.h>
#include <asm/errno.h>
#include <asm/processor.h>
#include "macro.h"
#include "protovirt.h"

// test

// vmxon region
struct vmxon_region {
	unsigned int revision_id;
	unsigned char data[4092];
} __attribute__((packed));

struct vmcs_region {
	unsigned int revision_id;
	unsigned int abort_indicator;
	unsigned char data[4088];
} __attribute__((packed));

struct vmxon_region vmxonRegion __attribute__((aligned(4096))) = {0};
struct vmcs_region vmcsRegion __attribute__((aligned(4096))) = {0};
unsigned char jb_msr_bitmap[4096] __attribute__((aligned(4096))) = {0,};
struct guest_registers gregs;
unsigned long vmlaunch_start = 0;

// guest vm stack size
#define GUEST_STACK_SIZE (1024 * 1024 * 64)
unsigned char guest_stack[GUEST_STACK_SIZE] __attribute__((aligned(4096))) = {0,};
unsigned long jb_guest_stack = 0;

int jb_2nd_boot(void);
void jb_rest_init(void);
static void guest_code(void)
{
	pr_info("[JB] guest_code hello~!\n");
	//jb_2nd_boot();
}

int _vmlaunch(struct guest_registers *gr)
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

	//pr_info("[JB] gregs rax-%lx, rbx-%lx, rcx-%lx, rdx-%lx, rdi-%lx\n", gr->rax, gr->rbx, gr->rcx, gr->rdx, gr->rdi);
	return ret;
}

int _vmresume(struct guest_registers *gr)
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

	//pr_info("[JB] gregs rax-%lx, rbx-%lx, rcx-%lx, rdx-%lx, rdi-%lx\n", gr->rax, gr->rbx, gr->rcx, gr->rdx, gr->rdi);
	return ret;
}

// CH 23.6, Vol 3
// Checking the support of VMX
bool vmxSupport(void)
{
    int getVmxSupport, vmxBit;
    __asm__("mov $1, %rax");
    __asm__("cpuid");
    __asm__("mov %%ecx , %0\n\t":"=r" (getVmxSupport));
    vmxBit = (getVmxSupport >> 5) & 1;
    if (vmxBit == 1){
        return true;
    }
    else {
        return false;
    }
    return false;
}


// CH 23.7, Vol 3
// Enter in VMX mode
bool getVmxOperation(void) {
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
	vmxonRegion.revision_id = vmcs_revision_id();
	vmxon_phy_region = __pa(&vmxonRegion);
	if (_vmxon(vmxon_phy_region))
		return false;
	return true;
}


// CH 24.2, Vol 3
// allocating VMCS region
bool vmcsOperations(void) {
	unsigned long vmcsPhyRegion = 0;

	vmcsRegion.revision_id = vmcs_revision_id();
	vmcsPhyRegion = __pa(&vmcsRegion);
	/*
	if (allocVmcsRegion()){
		vmcsPhyRegion = __pa(vmcsRegion);
		*(uint32_t *)vmcsRegion = vmcs_revision_id();
	}
	else {
		return false;
	} */

	//making the vmcs active and current
	if (_vmptrld(vmcsPhyRegion))
		return false;
	return true;
}

// CH 26.2.1, Vol 3
// Initializing VMCS control field
bool initVmcsControlField(void) {
	// checking of any of the default1 controls may be 0:
	//not doing it for now.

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

	// we want guest to directly handle several instructions, to do so, 
	// -- disable RDTSC / TSC_OFFSETTING
	// -- disable cr3 load/store exiting
	// -- enable secondary control and enable rdtscp
	procbased_control_final &= (~CPU_BASED_RDTSC_EXITING);
	procbased_control_final &= (~CPU_BASED_USE_TSC_OFFSETTING);
	procbased_control_final &= (~CPU_BASED_CR3_LOAD_EXITING);
	procbased_control_final &= (~CPU_BASED_CR3_STORE_EXITING);
	procbased_control_final |= CPU_BASED_USE_MSR_BITMAPS;
	procbased_control_final |= ACTIVATE_SECONDARY_CONTROLS;

	// secondary control
	// -- enable rdtscp
	// -- enable invpcid
	// -- enable xsaves
	procbased_secondary_control_final |= SECONDARY_EXEC_RDTSCP;
	procbased_secondary_control_final |= SECONDARY_EXEC_ENABLE_INVPCID;
	procbased_secondary_control_final |= SECONDARY_EXEC_XSAVES;
	procbased_secondary_control_final &= (~SECONDARY_EXEC_ENABLE_EPT); // disable EPT

	pr_info("jinbum: procbased_control_final[12] (RDTSC exiting): %08x\n", procbased_control_final & (1 << 12));

	/* CH 24.7.1, Vol 3
	// for supporting 64 bit host
	//uint32_t host_address_space = 1 << 9;
	vm_exit_control_final = vm_exit_control_final | host_address_space;
	*/
	/* To enable secondary controls
	// procbased_control_final = procbased_control_final | ACTIVATE_SECONDARY_CONTROLS;
	*/
	/* for enabling unrestricted guest mode
	uint64_t unrestricted_guest = 1 << 7;
	// for enabling ept
	uint64_t enabling_ept = 1 << 1;
	//uint32_t procbased_secondary_control_final = procbased_secondary_control_final | unrestricted_guest | enabling_ept;
	*/

	// writing the value to control field
	vmwrite(PIN_BASED_VM_EXEC_CONTROLS, pinbased_control_final);
	vmwrite(PROC_BASED_VM_EXEC_CONTROLS, procbased_control_final);
	vmwrite(PROC2_BASED_VM_EXEC_CONTROLS, procbased_secondary_control_final);
	vmwrite(VM_EXIT_CONTROLS, vm_exit_control_final);
	vmwrite(VM_ENTRY_CONTROLS, vm_entry_control_final);
	// to ignore the guest exception
	// maybe optional
	vmwrite(EXCEPTION_BITMAP, 0);

	vmwrite(VIRTUAL_PROCESSOR_ID, 0);

	vmwrite(VM_EXIT_CONTROLS, __rdmsr1(MSR_IA32_VMX_EXIT_CTLS) |
		VM_EXIT_HOST_ADDR_SPACE_SIZE);
	
	// Clear VM_ENTRY_IA32E_MODE if we want guest to start from real-mode.
	vmwrite(VM_ENTRY_CONTROLS, __rdmsr1(MSR_IA32_VMX_ENTRY_CTLS) | VM_ENTRY_IA32E_MODE);
	//vmwrite(VM_ENTRY_CONTROLS, __rdmsr1(MSR_IA32_VMX_ENTRY_CTLS));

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
	vmwrite(MSR_BITMAP, virt_to_phys(jb_msr_bitmap));

	pr_info("[JB] GUEST_FS_BASE: %lx\n", vmreadz(GUEST_FS_BASE));
	// setting up rip and rsp for guest
    do {
    	void *costum_rip;
	    void *costum_rsp;
	    costum_rsp = &guest_stack[GUEST_STACK_SIZE];
		//costum_rsp = jb_guest_stack;
	    //costum_rip = jb_2nd_boot;
		//costum_rip = guest_code;
		costum_rip = jb_rest_init;
	    vmwrite(GUEST_RSP, (uint64_t)costum_rsp);
	    vmwrite(GUEST_RIP, (uint64_t)costum_rip);
    } while (0);

	pr_info("[JB] before launch: GUEST_RSP: %lx, GUEST_RIP: %lx, GUEST_CR3: %lx\n", vmreadz(GUEST_RSP), vmreadz(GUEST_RIP), vmreadz(GUEST_CR3));
	//(void)guest_code;
	return true;
}

#define EXIT_REASON_CPUID 10
#define EXIT_REASON_CR_ACCESS 28
#define EXIT_REASON_MSR_READ 31
#define EXIT_REASON_MSR_WRITE 32

void jb_handle_vmexit(unsigned long reason, struct guest_registers *gr)
{
	if (reason == EXIT_REASON_MSR_READ) {
		unsigned long val = __rdmsr((unsigned int)gr->rcx);
		unsigned int edx = (unsigned int)((val & 0xffffffff00000000) >> 32);
		unsigned int eax = (unsigned int)(val & 0x00000000ffffffff);
		unsigned long rip;

		//pr_info("[JB] rdmsr input: %08x\n", (unsigned int)gr->rcx);

		/*
		gr->rdx = gr->rdx & 0xffffffff00000000;
		gr->rdx = gr->rdx | edx;
		gr->rax = gr->rax & 0x00000000ffffffff;
		gr->rax = gr->rax | eax; */
		gr->rdx = edx;
		gr->rax = eax;

		vmwrite(GUEST_RIP, vmreadz(GUEST_RIP) + 2); // rdmsr == 2byte instructions
		//pr_info("[JB] after handle MSR_READ: GUEST_RIP %lx, rdmsr val: %lx\n", vmreadz(GUEST_RIP), val);
	}
	else if (reason == EXIT_REASON_MSR_WRITE) {
		// emulation
		native_write_msr((unsigned int)gr->rcx, (unsigned int)gr->rax, (unsigned int)gr->rdx);

		// skip
		vmwrite(GUEST_RIP, vmreadz(GUEST_RIP) + 2);
		//pr_info("[JB] after handle MSR_WRITE: GUEST_RIP %lx, val: %08x, low: %08x, high: %08x\n", vmreadz(GUEST_RIP), (unsigned int)gr->rcx, (unsigned int)gr->rax, (unsigned int)gr->rdx);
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
		else if (ptr[0] == 0x41 && ptr[1] == 0x0f && ptr[2] == 0x20 && ptr[3] == 0xde) {
			// mov %cr3,%r14 - rdtsc emulation test
			gr->rax = (unsigned long)rdtsc_ordered();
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
			pr_info("[JB] CR3_ACCESS - not supported!\n");
		}

		// skip instruction
		pr_info("[JB] after handle CR3_ACCESS: GUEST_RIP %lx, cr3 val: %lx\n", vmreadz(GUEST_RIP), cr3);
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
		//pr_info("[JB] exit reason cpuid, rip: %lx\n", vmreadz(GUEST_RIP));

		// skip instruction
		vmwrite(GUEST_RIP, vmreadz(GUEST_RIP) + 2);
	}
	else {
		pr_info("[JB] exit reason %ld not supported\n", reason);
	}
}

static bool vm_launch_status = false;
static bool vm_launched = false;
unsigned long run_vm_vmx(void);
//#include "run_vm.S"

#define RFLAGS_ZERO_FLAG (1 << 6)
#define RFLAGS_CARRY_FLAG (1)
bool vm_succed(unsigned long flags)
{
	if ((flags & RFLAGS_ZERO_FLAG) != 0) {
		pr_info("VM fail valid error\n");
		return false;
	}
	if ((flags & RFLAGS_CARRY_FLAG) != 0) {
		pr_info("VM fail invalid error\n");
		return false;
	}
	return true;
}

void initVmLaunchProcess(void){
	unsigned long exit_reason;
	unsigned long flags;
	int vmlaunch_status;
	int i = 0;

	//gregs.rip = (unsigned long)jb_2nd_boot;
	//gregs.rsp = (unsigned long)&guest_stack[GUEST_STACK_SIZE];

/*
	flags = run_vm_vmx();
	pr_info("[JB] run_vm flags %lx\n", flags);
	if (vm_succed(flags) == false) {
		vm_launch_status = false;
		return;
	} */

	pr_info("[JB] right before vmlaunch..\n");
	vmlaunch_start = 1;
	vmlaunch_status = _vmlaunch(&gregs);
	vmlaunch_start = 0;
	if (vmlaunch_status != 0){
		vm_launch_status = false;
		pr_info("[JB] _vmlaunch error!\n");
		return;
	}
	exit_reason = (unsigned long)vmExit_reason();
	printk(KERN_INFO "VMLAUNCH: VM exit reason is %lu!\n", exit_reason);
	jb_handle_vmexit(exit_reason, &gregs);
	vm_launch_status = true;
	vm_launched = true;

	pr_info("[JB] after launch: GUEST_RSP: %lx, GUEST_RIP: %lx\n", vmreadz(GUEST_RSP), vmreadz(GUEST_RIP));

	do {
		vmlaunch_start = 1;
		vmlaunch_status = _vmresume(&gregs);
		vmlaunch_start = 0;
		if (vmlaunch_status != 0) {
			printk(KERN_INFO "VMRESUME failed!\n");
			break;
		}

		exit_reason = (unsigned long)vmExit_reason();
		//printk(KERN_INFO "VMLAUNCH: VM exit reason is %lu!\n", exit_reason);
		jb_handle_vmexit(exit_reason, &gregs);
		//pr_info("[JB] after resume: GUEST_RSP: %lx, GUEST_RIP: %lx\n", vmreadz(GUEST_RSP), vmreadz(GUEST_RIP));
		i++;
	} while (1);

	return;
}
bool vmxoffOperation(void)
{
	if (deallocate_vmxon_region()) {
		printk(KERN_INFO "Successfhandle_vmexitully freed allocated vmxon region!\n");
	}
	else {
		printk(KERN_INFO "Error freeing allocated vmxon region!\n");
	}
	if (deallocate_vmcs_region()) {
		printk(KERN_INFO "Successfully freed allocated vmcs region!\n");
	}
	else {
		printk(KERN_INFO "Error freeing allocated vmcs region!\n");
	}
	asm volatile ("vmxoff\n" : : : "cc");
	return true;
}

void protovirt_start_init(void)
{
    pr_info("[JB] protovirt - start_init start\n");

	memset(&gregs, 0, sizeof(gregs));

    if (!vmxSupport()){
		printk(KERN_INFO "VMX support not present! EXITING");
		return;
	}
	else {
		printk(KERN_INFO "VMX support present! CONTINUING");
	}
	if (!getVmxOperation()) {
		printk(KERN_INFO "VMX Operation failed! EXITING");
		return;
	}
	else {
		printk(KERN_INFO "VMX Operation succeeded! CONTINUING");
	}
	if (!vmcsOperations()) {
		printk(KERN_INFO "VMCS Allocation failed! EXITING");
		return;
	}
	else {
		printk(KERN_INFO "VMCS Allocation succeeded! CONTINUING");
	}
	if (!initVmcsControlField()) {
		printk(KERN_INFO "Initialization of VMCS Control field failed! EXITING");
		return;
	}
	else {
		printk(KERN_INFO "Initializing of control fields to the most basic settings succeeded! CONTINUING");
	}

	initVmLaunchProcess();

	if (!vm_launch_status) {
		printk(KERN_INFO "VMLAUNCH failed! EXITING");
		return;
	}
	else {
		printk(KERN_INFO "VMLAUNCH succeeded! CONTINUING");
	}

    if (!vmxoffOperation()) {
		printk(KERN_INFO "VMXOFF operation failed! EXITING");
		return;
	}
	else {
		printk(KERN_INFO "VMXOFF Operation succeeded! CONTINUING\n");
	}
}

void protovirt_end_exit(void)
{
    printk(KERN_INFO "Unloading the driver\n");
	return;
}

//module_init(start_init);
//module_exit(end_exit);

//MODULE_LICENSE("GPL V3");
//MODULE_AUTHOR("Shubham Dubey");
//MODULE_DESCRIPTION("ProtoVirt- A minimalistic Hypervisior ");
