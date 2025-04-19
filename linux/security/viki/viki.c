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

void viki_start(void)
{
	pr_info("viki: viki_start start\n");

	if (!viki_check_env())
		return;
	pr_info("viki: viki_check_env done\n");

	if (!viki_enter())
		return;
	pr_info("viki: viki_enter done\n");
	
	if (!viki_alloc())
		return;
	pr_info("viki: viki_alloc done\n");

	if (!viki_init_ctrl())
		return;
	pr_info("viki: viki_init_ctrl done\n");

	// main loop
	viki_run();
	pr_info("viki: viki_run exit\n");

	// viki-note:
	// we do clean-up here only when something went wrong with viki_run()
	viki_exit();
}

