# VIKI: Virtualization-based In-Kernel Isolation

VIKI is a small security monitor that is built into the Linux kernel and isolated from it by hardware virtualization.
During boot, VIKI takes over hypervisor mode and moves the rest of the kernel into a nested VM. From then on, the kernel runs as VIKI's guest.

To a cloud provider, the result is just a Linux kernel image. To the person who launches the VM, it is a monitor they can read, modify and build themselves.

> **Status: research prototype.** VIKI targets Linux 5.4.275 on Intel VMX with a single vCPU.
> The isolation is incomplete (see [Current limitations](#current-limitations)), so do not rely on it for security yet.

![VIKI overview](assets/overview.png)

## Why VIKI

Confidential computing removes the cloud host from the guest's trust boundary. The guest must then defend itself against **host-to-guest attacks**, in which a malicious host feeds it hostile CPUID values, MSR values, device I/O or interrupts.

These attacks are practical. [BadAML](https://doi.org/10.1145/3719027.3765123) (ACM CCS 2025), first presented as [AML Injection Attacks on Confidential VMs](https://www.os.is.s.u-tokyo.ac.jp/en/publication/conference/2024-blackhat-takekoshi/) at Black Hat Europe 2024, uses host-supplied ACPI tables to run arbitrary code in the guest kernel without affecting attestation. Its authors propose a sandbox for the ACPI interpreter and evaluated it on 18 cloud confidential VM configurations across AWS, Azure, Google Cloud and Oracle.

A common defense is a privileged layer inside the VM, below the guest OS. On Azure, [OpenHCL](https://techcommunity.microsoft.com/blog/windowsosplatform/openhcl-the-new-open-source-paravisor/4273172) plays this role as a "paravisor". It runs as the L1 VMM of a TDX VM, or at VMPL0 of an SEV-SNP VM. AWS Nitro Enclaves also rely on hypervisor-based isolation, although an enclave is a separate VM beside its parent rather than a nested one.

These layers are part of the user's trusted computing base, but the provider chooses, builds and deploys them:

- **Hard to audit.** Open source alone is not enough, because the deployed build can differ from the public code. According to a Black Hat Europe presentation, this is the case for OpenHCL: the version running in Azure is not identical to the open-source one. Users need a way to verify what is actually deployed.
  <!-- TODO: confirm this claim against the slides or paper of the Black Hat Europe 2024 talk cited above, then link it here -->
- **Hard to change.** Users cannot add their own hardening or policy.

VIKI puts that layer in the user's hands. Because it ships as part of the kernel, it should fit wherever a provider accepts a custom kernel and exposes a suitable virtualization feature.

A user-built monitor could provide:

- hardening against host-to-guest attacks, such as filtering CPUID, MSR and I/O values
- kernel integrity monitoring
- write protection for critical kernel code and data

These are goals. Today VIKI implements the isolation base and one write-protection example.

## Design

| Level | What runs there | Role |
|---|---|---|
| L0 | Cloud provider's hypervisor | Runs the VM |
| L1 | VIKI | Owns the nested page tables and handles VM exits |
| L2 | The Linux kernel and user space | Runs normally, within VIKI's limits |

**One image, two privilege levels.** VIKI and Linux are linked into the same `vmlinux`. VIKI needs no separate hypervisor image, bootloader or guest image.

**Late launch.** Linux boots normally in L1 until the end of `start_kernel()`, where VIKI takes over. Linux then continues from the same point in L2, so VIKI does not have to emulate early boot. Everything that runs before the switch is trusted.

**Small and simple by rule.** VIKI's code is meant to follow rules that make it easy to audit:

- code and data live in dedicated linker sections
- no heap, only a private stack and global data
- no function pointers or `goto`
- no calls to non-inline kernel functions outside VIKI

**Replaceable backends.** The common code calls a small set of hooks: check, enter, allocate, initialize, protect, run and exit. Only Intel VMX is implemented. The diagram also shows TDX TD Partitioning and Arm CCA Planes as planned backends.

## How isolation works

### Boot flow

1. `start_kernel()` reaches `arch_call_rest_init()`, which calls `viki_start()` instead of `rest_init()`.
2. VIKI switches to its own stack and records the system RAM layout.
3. It checks for VMX, executes `VMXON` and loads a VMCS.
4. It builds the Extended Page Tables (EPT) and copies the current CPU state into the VMCS as the guest state.
5. It marks the protected kernel data read-only.
6. `VMLAUNCH` starts the guest at `viki_rest_init()`, which calls the original `rest_init()`. Linux finishes booting in L2.
7. VIKI stays in a loop that handles VM exits and resumes the guest.

### Memory isolation

The EPT is an identity map of the first 512 GB, so guest physical addresses do not change. VIKI only changes the permissions. Because the CPU applies the EPT after the guest's own page tables, L2 cannot regain access by editing its page tables.

| Region | L2 access | Purpose |
|---|---|---|
| VIKI code (`.text.viki`) | none | Hide and protect the monitor's code |
| VIKI data (`.bss.viki`): stack, VMCS, EPT, saved registers | read | Protect the monitor's state from changes |
| Protected kernel data (currently one 4 KB test page) | read | Show how VIKI can protect the kernel from itself |
| Other memory in the 2 MB blocks holding VIKI data or protected data | read, write | Side effect of splitting those blocks into 4 KB pages |
| Everything else | read, write, execute | Normal kernel operation |

VIKI data is protected against writes but is **not secret** from the guest.

### VM exits

| Event | Current behavior |
|---|---|
| CPUID | Runs the instruction in L1 and returns the result unchanged |
| MSR access that exits | Passed through unchanged. The MSR bitmap is empty, so most MSR accesses do not exit |
| CR3 access | Exits are disabled where the CPU allows it. Otherwise a few instruction encodings are emulated |
| External interrupts | Delivered directly to L2 |
| EPT violation | Logged, then the CPU is halted in an endless loop |

These handlers are where host-to-guest filtering and other policies would go. No filtering exists yet.

## Current limitations

**Isolation gaps**

- **Shared page tables and CPU tables.** VIKI runs on the same page tables, GDT and IDT as the guest, and L2 can write to them. A compromised L2 kernel could use this to take control of VIKI.
- **Calls into guest-writable code.** VIKI still calls kernel functions such as `printk()`, including while handling VM exits.
- **No DMA protection.** L2 controls the devices, and device DMA does not go through the EPT.
- **Only one vCPU.** Any additional CPU would run outside VIKI's control.

**Functional limits**

- No fallback: if VMX is unavailable, the kernel does not finish booting.
- The kernel must be loaded below 1 GB physical, and KASLR is disabled in the test setup.
- VIKI code and data must each fit within a single 2 MB block. The size is checked, but crossing a block boundary is not.
- EPT entries use the uncacheable memory type, which could make the guest very slow when that type is honored.

## Can VIKI run on today's clouds?

Checked against provider documentation in December 2026. Nothing here has been tested on a real cloud instance.

VIKI does not need to boot in a special mode. The kernel starts normally, and the provider only has to expose the virtualization feature to the VM.

**Regular VMs: likely yes, on selected Intel instances.**

| Provider | Nested virtualization | Notes |
|---|---|---|
| [AWS](https://docs.aws.amazon.com/AWSEC2/latest/UserGuide/amazon-ec2-nested-virtualization.html) | Selected Intel families, including M7i, M8i, C7i, C8i, R7i and R8i | Off by default. KVM and Hyper-V are the supported L1 hypervisors |
| [Google Cloud](https://docs.cloud.google.com/compute/docs/instances/nested-virtualization/overview) | Many Intel machine types; not E2, Arm, or most memory-optimized and AMD types | Must be enabled. KVM is the only supported L1 hypervisor |
| [Azure](https://learn.microsoft.com/en-us/azure/virtual-machines/sizes/general-purpose/dsv5-series) | Selected sizes, such as Dsv5 | Supported by VM size |

VIKI is not a listed L1 hypervisor on AWS or Google Cloud, so it may work but would be unsupported.

In a regular VM, VIKI can only protect against a compromised guest kernel. **It cannot protect against the host**, which can still read and change all VM memory, including VIKI's.

**Confidential VMs: not with the current VMX backend.**

- **Intel TDX:** VMX instructions are [not allowed inside an L1 TD](https://lpc.events/event/18/contributions/1918/attachments/1632/3406/02-lpc2024_mc_tdp_vtpm.pdf). VIKI needs a TD Partitioning backend that uses `TDCALL` instead.
- **AMD SEV-SNP:** VIKI needs a new backend, probably one that runs VIKI at VMPL0 and Linux at a lower privilege level.
- **Azure:** nested virtualization is listed as not supported on the [DCesv6 (TDX)](https://learn.microsoft.com/en-us/azure/virtual-machines/sizes/general-purpose/dcesv6-series) and [DCasv6 (SEV-SNP)](https://learn.microsoft.com/en-us/azure/virtual-machines/sizes/general-purpose/dcasv6-series) sizes. Microsoft also says that all Azure IaaS confidential VMs already use a paravisor, so the most privileged layer is probably taken.
- **AWS and Google Cloud:** the documentation we checked does not say whether a customer kernel can use TD Partitioning or VMPL0.

**Still to find out**

1. Does any provider let a customer's TDX guest create L2 VMs? A guest should be able to check this by reading the `NUM_L2_VMS` field of its TD metadata.
2. Does any provider run a customer's SEV-SNP guest at VMPL0 and let it start vCPUs at lower levels?
3. Can remote attestation prove which VIKI build is running? Without that, users can audit the source but not the deployed VM.

## Repository layout

The repository contains only the files that VIKI adds or changes, not a full kernel tree.

| Path | Contents |
|---|---|
| `linux/security/viki/viki.c` | Common startup flow and backend hooks |
| `linux/security/viki/vmx.c`, `vmx.h` | Intel VMX backend: EPT, VMCS and VM exits |
| `linux/security/viki/attr.h` | Section attributes for VIKI code and data |
| `linux/init/main.c` | Hook that starts VIKI during boot |
| `linux/arch/x86/kernel/vmlinux.lds.S` | Dedicated sections for VIKI code and data |
| `config/config-linux-5.4.275` | Kernel configuration |
| `run-qemu.sh` | QEMU test script |

## Trying it out

These steps were reconstructed from the repository and have not been re-tested recently. You need an Intel machine with nested KVM enabled.

1. Download Linux 5.4.275 and copy the contents of `linux/` over it.
2. Add `obj-y += viki/` to the kernel's `security/Makefile`. This change is not in the repository.
3. Copy `config/config-linux-5.4.275` to `.config`, then run `make olddefconfig` and `make bzImage`.
4. In `run-qemu.sh`, set `KERNEL` and `INITRD` to your own paths. Create a `share/` directory next to the script, or remove the `-fsdev` and `-device` lines.
5. Run `./run-qemu.sh` and look for `viki:` messages in the console.

To see the protection work, uncomment the write to `viki_test_protected_data` in `viki_rest_init()` (`linux/init/main.c`). VIKI should report an EPT violation and stop the VM.

## Next steps

1. Close the isolation gaps: give VIKI its own page tables, GDT and IDT, and remove its calls into the kernel.
2. Build a first demo that blocks BadAML-style code injection. Linux 5.4 loads and runs the ACPI tables after VIKI takes over, so making kernel code read-only through EPT should stop AML from overwriting it. AML could still change kernel data, so this is only a partial defense. QEMU can supply custom ACPI tables, so the demo does not need a confidential VM.
3. Test the VMX backend on a cloud instance with nested virtualization.
4. Answer the confidential VM questions above, then choose between a TD Partitioning and an SEV-SNP backend.
5. Add host-to-guest filtering, such as for CPUID and MSR values.
6. Support multiple vCPUs and a current kernel version.

## License

See [LICENSE](LICENSE).
