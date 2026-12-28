SUMMARY = "Userspace poll() demo for the tkemp counter interrupt"
DESCRIPTION = "Blocks on /dev/tkemp-counter for the counter's fabric interrupt, samples the counter via TKEMP_IOC_GET_COUNTER, and prints one line per increment until Ctrl-C. Exercises the driver's poll()/wait-queue wakeup path from userspace."
LICENSE = "MIT"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/MIT;md5=0835ade698e0bcf8506ecda2f7b4f302"

SRC_URI = "file://counter_poll_loop.py"

S = "${WORKDIR}"

# Pure interpreter script; nothing to compile.
do_compile[noexec] = "1"

do_install() {
    install -d ${D}${bindir}
    install -m 0755 ${WORKDIR}/counter_poll_loop.py ${D}${bindir}/counter-poll-loop
}

# The script is Python; it needs the interpreter at runtime.
RDEPENDS:${PN} += "python3"