#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/kvm.h>
#include <linux/slab.h>
#include <linux/gfp.h>
#include <linux/mm.h>
#include <uapi/asm/bootparam.h>
#include <asm/io.h>
#include "macro.h"
#include "protovirt.h"

#define HYPCC_IOCTL_NUMBER 7799
#define BOOT_PARAM_START (0x10000)
#define FIRMWARE_START (0xffff0000)

extern unsigned long hypcc_code32_start;

// bzImage data
struct hypcc_data {
    size_t length;
    char *buffer; // bzImage
};

static char hypcc_bzimage[1024 * 1024 * 12] __attribute__((aligned(1024 * 1024))) = {0,}; // 12mb global mem
static char hypcc_vm[1024 * 1024 * 128] __attribute__((aligned(1024 * 1024))) = {0,};  // 128mb for l2 vm

// same functions
bool vmxSupport(void);
bool getVmxOperation(void);
bool vmcsOperations(void);
bool initVmLaunchProcess(void);
bool vmxoffOperation(void);

// set guest context for direct boot
void hypcc_init_vmcs_guest_ctx_direct(void)
{
	// L0 qemu without ovmf
	// L1 kvmtool
	/*  got from static int __set_sregs(struct kvm_vcpu *vcpu, struct kvm_sregs *sregs) in arch/x86/kvm/x86.c
	[   12.949647] hypcc: idt: limit ffff, base 0
	[   12.950345] hypcc: gdt: limit ffff, base 0
	[   12.951138] hypcc: cr2 0, cr3 0, cr4 0, cr8 0
	[   12.951974] hypcc: efer 0
	[   12.952483] hypcc: cs: base 10000, limit ffff, selector 1000
	[   12.953659] hypcc: ds: base 10000, limit ffff, selector 1000
	[   12.954975] hypcc: es: base 10000, limit ffff, selector 1000
	[   12.956306] hypcc: fs: base 10000, limit ffff, selector 1000
	[   12.957442] hypcc: gs: base 10000, limit ffff, selector 1000
	[   12.958575] hypcc: ss: base 10000, limit ffff, selector 1000
	[   12.959583] hypcc: tr: base 0, limit ffff, selector 0
	[   12.960400] hypcc: ldt: base 0, limit ffff, selector 0
	*/

	// IDT
	vmwrite(GUEST_IDTR_BASE, 0);
	vmwrite(GUEST_IDTR_LIMIT, -1);

	// GDT
	vmwrite(GUEST_GDTR_BASE, 0);
	vmwrite(GUEST_GDTR_LIMIT, -1);

	// CS
	vmwrite(GUEST_CS_SELECTOR, 0x1000);
	vmwrite(GUEST_CS_BASE, 0x10000);
	vmwrite(GUEST_CS_LIMIT, -1);
	vmwrite(GUEST_CS_AR_BYTES, 0xa09b);  // what is this?

	// DS
	vmwrite(GUEST_DS_SELECTOR, 0x1000);
	vmwrite(GUEST_DS_BASE, 0x10000);
	vmwrite(GUEST_DS_LIMIT, -1);
	vmwrite(GUEST_DS_AR_BYTES, 0xc093);

	// ES
	vmwrite(GUEST_ES_SELECTOR, 0x1000);
	vmwrite(GUEST_ES_BASE, 0x10000);
	vmwrite(GUEST_ES_LIMIT, -1);
	vmwrite(GUEST_ES_AR_BYTES, 0xc093);

	// FS
	vmwrite(GUEST_FS_SELECTOR, 0x1000);
	vmwrite(GUEST_FS_BASE, 0x10000);
	vmwrite(GUEST_FS_LIMIT, -1);
	vmwrite(GUEST_FS_AR_BYTES, 0xc093);

	// GS
	vmwrite(GUEST_GS_SELECTOR, 0x1000);
	vmwrite(GUEST_GS_BASE, 0x10000);
	vmwrite(GUEST_GS_LIMIT, -1);
	vmwrite(GUEST_GS_AR_BYTES, 0xc093);

	// SS
	vmwrite(GUEST_SS_SELECTOR, 0x1000);
	vmwrite(GUEST_SS_BASE, 0x10000);
	vmwrite(GUEST_SS_LIMIT, -1);
	vmwrite(GUEST_SS_AR_BYTES, 0xc093);

	// TR
	vmwrite(GUEST_TR_SELECTOR, 0);
	vmwrite(GUEST_TR_LIMIT, -1);
	vmwrite(GUEST_TR_AR_BYTES, 0x8b);
	vmwrite(GUEST_TR_BASE, 0);

	// LDT
	vmwrite(GUEST_LDTR_SELECTOR, 0);
	vmwrite(GUEST_LDTR_LIMIT, -1);
	vmwrite(GUEST_LDTR_AR_BYTES, 0x8b);
	vmwrite(GUEST_LDTR_BASE, 0);

	// EFER
	// ??

	// CR
	vmwrite(GUEST_CR0, 0);
	vmwrite(GUEST_CR3, 0);
	vmwrite(GUEST_CR4, 0);
}

// set guest context for firmware boot
void hypcc_init_vmcs_guest_ctx_firmware(void)
{
	// L0 qemu with ovmf
	// L1 kvmtool
	/*
	[    3.752172] hypcc: idt: limit ffff, base 0
	[    3.752494] hypcc: gdt: limit ffff, base 0
	[    3.752830] hypcc: cr2 0, cr3 0, cr4 0, cr8 0
	[    3.753173] hypcc: efer 0
	[    3.753389] hypcc: cs: base 10000, limit ffff, selector 1000
	[    3.753861] hypcc: ds: base 10000, limit ffff, selector 1000
	[    3.754317] hypcc: es: base 10000, limit ffff, selector 1000
	[    3.754786] hypcc: fs: base 10000, limit ffff, selector 1000
	[    3.755283] hypcc: gs: base 10000, limit ffff, selector 1000
	[    3.755878] hypcc: ss: base 10000, limit ffff, selector 1000
	[    3.756320] hypcc: tr: base 0, limit ffff, selector 0
	[    3.756724] hypcc: ldt: base 0, limit ffff, selector 0
	*/

}

bool hypcc_init_vmcs_ctrl(void)
{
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

	// set and clear options
	// todo...

	// ---------------------------------------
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
	//vmwrite(VM_ENTRY_CONTROLS, __rdmsr1(MSR_IA32_VMX_ENTRY_CTLS) | VM_ENTRY_IA32E_MODE);
	vmwrite(VM_ENTRY_CONTROLS, __rdmsr1(MSR_IA32_VMX_ENTRY_CTLS));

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
	// we need to modify these values!

	// based on firmware..
	// IDTR: selector == 0, base == 0, limit == 0xffff;

	// 1. set defaut settings
	vmwrite(GUEST_ES_SELECTOR, vmreadz(HOST_ES_SELECTOR));
	vmwrite(GUEST_CS_SELECTOR, vmreadz(HOST_CS_SELECTOR));
	vmwrite(GUEST_SS_SELECTOR, vmreadz(HOST_SS_SELECTOR));
	vmwrite(GUEST_DS_SELECTOR, vmreadz(HOST_DS_SELECTOR));
	vmwrite(GUEST_FS_SELECTOR, vmreadz(HOST_FS_SELECTOR));
	vmwrite(GUEST_GS_SELECTOR, vmreadz(HOST_GS_SELECTOR));
	vmwrite(GUEST_LDTR_SELECTOR, 0);
	vmwrite(GUEST_TR_SELECTOR, vmreadz(HOST_TR_SELECTOR));
	vmwrite(GUEST_INTR_STATUS, 0);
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

	// 2. overwrite settings
	hypcc_init_vmcs_guest_ctx_direct();

	/*
	// setting up rip and rsp for guest
	void *costum_rip;
	void *costum_rsp;

	unsigned long guest_stack[GUEST_STACK_SIZE];
	costum_rsp = &guest_stack[GUEST_STACK_SIZE];
	costum_rip = guest_code;
	vmwrite(GUEST_RSP, (uint64_t)costum_rsp);
	vmwrite(GUEST_RIP, (uint64_t)costum_rip); */

	return true;
}


bool hypcc_vmx_support(void)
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

static int hypcc_start_vm(void)
{
	if (!vmxSupport()){
		printk(KERN_INFO "VMX support not present! EXITING");
		return 0;
	}
	else {
		printk(KERN_INFO "VMX support present! CONTINUING");
	}
	if (!getVmxOperation()) {
		printk(KERN_INFO "VMX Operation failed! EXITING");
		return 0;
	}
	else {
		printk(KERN_INFO "VMX Operation succeeded! CONTINUING");
	}
	if (!vmcsOperations()) {
		printk(KERN_INFO "VMCS Allocation failed! EXITING");
		return 0;
	}
	else {
		printk(KERN_INFO "VMCS Allocation succeeded! CONTINUING");
	}
	if (!hypcc_init_vmcs_ctrl()) {
		printk(KERN_INFO "Initialization of VMCS Control field failed! EXITING");
		return 0;
	}
	else {
		printk(KERN_INFO "Initializing of control fields to the most basic settings succeeded! CONTINUING");
	}
	if (!initVmLaunchProcess()) {
		printk(KERN_INFO "VMLAUNCH failed! EXITING");
		return 0;
	}
	else {
		printk(KERN_INFO "VMLAUNCH succeeded! CONTINUING");
	}

    if (!vmxoffOperation()) {
		printk(KERN_INFO "VMXOFF operation failed! EXITING");
		return 0;
	}
	else {
		printk(KERN_INFO "VMXOFF Operation succeeded! CONTINUING\n");
	}
    return 0;
}

static long hypcc_dev_ioctl(struct file *filp,
	unsigned int ioctl, unsigned long arg)
{
	struct hypcc_data user_data;

	if (ioctl == HYPCC_IOCTL_NUMBER) {
		if (copy_from_user(&user_data, (struct hypcc_data *)arg, sizeof(user_data))) {
            return -EFAULT;
        }
		pr_info("hypcc: HYPCC_IOCTL_NUMBER - %ld\n", user_data.length);

		if (user_data.length > sizeof(hypcc_bzimage)) {
			return -EINVAL;
		}
		
		if (copy_from_user(hypcc_bzimage, user_data.buffer, user_data.length)) {
            return -EFAULT;
        }

		pr_info("hypcc: HYPCC_IOCTL_NUMBER done, %lx - %lx - %02x\n", (unsigned long)&hypcc_bzimage, (unsigned long)virt_to_phys(&hypcc_bzimage), hypcc_vm[11]);

		hypcc_start_vm();
	} else {
		return -EINVAL;
	}

	return 0;
}

static struct file_operations hypcc_chardev_ops = {
	.unlocked_ioctl = hypcc_dev_ioctl,
	.llseek		= noop_llseek,
};

static struct miscdevice hypcc_dev = {
	HYPCC_MINOR,
	"hypcc",
	&hypcc_chardev_ops,
};

int __init hypcc_init(void)
{
	int r;

	r = misc_register(&hypcc_dev);
	if (r) {
		pr_err("hypcc: misc device register failed\n");
		return 0;
	}

	pr_info("hypcc: misc device register success\n");
	pr_info("hypcc: hypcc_bzimage, %lx - %lx\n", (unsigned long)&hypcc_bzimage, (unsigned long)virt_to_phys(&hypcc_bzimage));
	pr_info("hypcc: hypcc_vm, %lx - %lx\n", (unsigned long)&hypcc_vm, (unsigned long)virt_to_phys(&hypcc_vm));

    (void)hypcc_start_vm;
	return 0;
}
__initcall(hypcc_init);

void hypcc_exit(void)
{
	misc_deregister(&hypcc_dev);
	return;
}

//module_init(hypcc_init);
//module_exit(hypcc_exit);
