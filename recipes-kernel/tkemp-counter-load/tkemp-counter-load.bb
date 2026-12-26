SUMMARY = "Auto-load the tkemp counter platform driver at boot"
DESCRIPTION = "systemd oneshot that loads tkemp-counter after the counter device-tree overlay is applied"
LICENSE = "MIT"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/MIT;md5=0835ade698e0bcf8506ecda2f7b4f302"

inherit systemd

SRC_URI = "file://tkemp-counter-load.service"

S = "${WORKDIR}"

SYSTEMD_SERVICE:${PN} = "tkemp-counter-load.service"
SYSTEMD_AUTO_ENABLE = "enable"

RDEPENDS:${PN} += "kernel-module-tkemp-counter"

do_install() {
    install -d ${D}${systemd_system_unitdir}
    install -m 0644 ${WORKDIR}/tkemp-counter-load.service ${D}${systemd_system_unitdir}/
}