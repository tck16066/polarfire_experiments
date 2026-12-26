SUMMARY = "Minimal initramfs that hands over to the rootfs on /dev/mmcblk0p3"
DESCRIPTION = "Busybox-only cpio initramfs with a /init; bundled inside the kernel \
via INITRAMFS_IMAGE_BUNDLE rather than shipped as a separate image."
LICENSE = "MIT"

inherit core-image

IMAGE_INSTALL = "busybox e2fsprogs-resize2fs"

IMAGE_FSTYPES = "${INITRAMFS_FSTYPES}"
INITRAMFS_MAXSIZE = "175000"

# initramfs images carry no .rootfs suffix, so INITRAMFS_IMAGE_NAME matches
# the deployed name: tkemp-initramfs-mpfs-disco-kit.cpio.gz
IMAGE_NAME_SUFFIX = ""

# This is not a real rootfs: no image features, no extra users.
IMAGE_FEATURES = ""
EXTRA_USERS_PARAMS = ""

ROOTFS_POSTPROCESS_COMMAND += "tkemp_install_init; "
tkemp_install_init() {
    install -m 0755 ${THISDIR}/files/init ${IMAGE_ROOTFS}/init
    install -d ${IMAGE_ROOTFS}/proc ${IMAGE_ROOTFS}/sys ${IMAGE_ROOTFS}/dev ${IMAGE_ROOTFS}/newroot
}

# track the init script so editing it triggers a rebuild
do_rootfs[file-checksums] += "${THISDIR}/files/init:True"
