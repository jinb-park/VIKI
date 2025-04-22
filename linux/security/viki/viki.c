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
#include "viki.h"
#include "attr.h"

extern char _viki_text_start[], _viki_text_end[];
extern char _viki_data_start[], _viki_data_end[];

// host stack
#define HOST_STACK_SIZE (1024 * 1024)
#define HOST_STACK_START (1024 * 512)
static unsigned char viki_host_stack[HOST_STACK_SIZE] VIKI_DATA_ALIGNED = {0,};

// viki_change_stack for x86
static inline void viki_change_stack(void)
{
	unsigned long host_stack_addr = (unsigned long)viki_host_stack + HOST_STACK_START;
	asm volatile("mov %[stack], %%rsp" : : [stack]"r"(host_stack_addr) : "memory");
}

// viki_check_env
// - check if it has proper virtualization hardware support
bool __weak viki_check_env(void)
{
	return false;
}

// viki_enter
// - enter virtualization state. e.g., vmxon
bool __weak viki_enter(void)
{
	return false;
}

// viki_alloc
// - allocate VM control structure. e.g., VMCS in VMX
bool __weak viki_alloc(void)
{
	return false;
}

// viki_init_ctrl
// - initialize VM control structure. e.g., VMCS in VMX
bool __weak viki_init_ctrl(void)
{
	return false;
}

// viki_run
// - run vcpu. e.g., vmlaunch or vmresume in VMX
bool __weak viki_run(void)
{
	return false;
}

// viki_exit
// - exit or clean-up. e.g., vmxoff in VMX
bool __weak viki_exit(void)
{
	return false;
}

/*
 * Isolation: code region isolation
 *
 * -- code-level audit: ensure the followings.
 *   (1) We force this to invoke functions of
 *      which non-inline functions that reside in .text.viki
 *      and which kernel inline functions
 *   (2) We also have to make sure that
 *      kernel inline functions don't invoke non-inline functions
 *   (3) .text.viki resides in a section that is isolated from the others.
 *      it can be done through a linker script modification.
 * 
 * -- binary-level audit: ensure the followings.
 *   (1) ensure this has no call to outside of VIKI
 * 
 * Isolation: static control flow
 * -- no use of function pointer
 * -- no use of goto
 * 
 * Isolation: data isolation
 * 
 * -- VIKI never uses heap data for the sake of simplicity. (no need of managing heap reduces complexity)
 * -- VIKI only uses stack and global data.
 * -- VIKI's stack/global data reside in .bss.viki which is isloated from the others.
*/
void VIKI_CODE viki_start(void)
{
	viki_log_info("viki: viki_start start\n");

	viki_change_stack();
	viki_log_info("viki: viki_change_stack done\n");

	if (!viki_check_env())
		return;
	viki_log_info("viki: viki_check_env done\n");

	if (!viki_enter())
		return;
	viki_log_info("viki: viki_enter done\n");
	
	if (!viki_alloc())
		return;
	viki_log_info("viki: viki_alloc done\n");

	if (!viki_init_ctrl())
		return;
	viki_log_info("viki: viki_init_ctrl done\n");

	// main loop
	viki_run();
	viki_log_info("viki: viki_run exit\n");

	// viki-note:
	// we do clean-up here only when something went wrong with viki_run()
	viki_exit();
}

