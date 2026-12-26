SUMMARY = "Ship the counter device-tree overlay in the rootfs and apply it at boot"
DESCRIPTION = "Installs /boot/overlays/counter_overlay.dtbo and a systemd unit that applies it via configfs at boot"
LICENSE = "MIT"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/MIT;md5=0835ade698e0bcf8506ecda2f7b4f302"

SRC_URI = "file://counter-overlay.service"

S = "${WORKDIR}"

inherit systemd

SYSTEMD_SERVICE:${PN} = "counter-overlay.service"
SYSTEMD_AUTO_ENABLE = "enable"

# ensure the overlay built by dt-overlay-mchp is deployed before we copy it
do_install[depends] += "dt-overlay-mchp:do_deploy"

do_install() {
    install -d ${D}/boot/overlays
    install -m 0644 ${DEPLOY_DIR_IMAGE}/overlays/counter_overlay.dtbo ${D}/boot/overlays/counter_overlay.dtbo

    install -d ${D}${systemd_system_unitdir}
    install -m 0644 ${WORKDIR}/counter-overlay.service ${D}${systemd_system_unitdir}/
}

FILES:${PN} += "/boot/overlays/counter_overlay.dtbo"
