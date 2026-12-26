# Bundle the tkemp update initramfs into the kernel itself.
# INITRAMFS_IMAGE_BUNDLE=1 embeds the cpio in the kernel binary
# (CONFIG_INITRAMFS_SOURCE), so the FIT image still carries exactly one kernel
# and no separate ramdisk node.
INITRAMFS_IMAGE = "tkemp-initramfs"
INITRAMFS_IMAGE_BUNDLE = "1"
