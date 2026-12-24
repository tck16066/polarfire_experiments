# Enable dt-overlay-mchp for the Discovery Kit and add the counter overlay
COMPATIBLE_MACHINE:append:mpfs-disco-kit = "|mpfs-disco-kit"
DT_MACHINE:mpfs-disco-kit = "mpfs_disco"
DT_FILES_PATH:mpfs-disco-kit = "${WORKDIR}/git/mpfs_disco"

FILESEXTRAPATHS:prepend := "${THISDIR}/files:"

SRC_URI += "file://counter_overlay.dts"

do_configure:append() {
    if [ -d "${WORKDIR}/git" ]; then
        install -d ${WORKDIR}/git/mpfs_disco
        install -m 644 ${WORKDIR}/counter_overlay.dts ${WORKDIR}/git/mpfs_disco/
    fi
}
