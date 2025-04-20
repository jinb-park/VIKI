#!/bin/sh

INITRD=/home/jinbum/mte-attack/busybox-1.36.1/initramfs.cpio.gz
KERNEL=/home/jinbum/mte-attack/linux-5.4.275/arch/x86/boot/bzImage

QEMU=qemu-system-x86_64
#QEMU=/home/jinbum/github/qemu-8.0.2/build/qemu-system-x86_64

#./copy.sh
#GDBO="-gdb tcp::5000 -S"
GDBO=""

$QEMU \
	-m 2G \
	-smp 1 \
	-kernel $KERNEL \
	-append "console=ttyS0 root=/dev/ram rdinit=/sbin/init nokaslr" \
    -initrd $INITRD \
    -fsdev local,id=test_dev,path=share/,security_model=mapped,multidevs=remap \
    -device virtio-9p-pci,fsdev=test_dev,mount_tag=share \
	-enable-kvm \
    -cpu host,+x2apic \
	-nographic ${GDBO}
    
# -gdb tcp::5000 -S \
