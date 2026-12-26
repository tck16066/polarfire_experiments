SUMMARY = "Platform driver + char device for the tkemp counter AXI slave"
DESCRIPTION = "Out-of-tree kernel module exposing the counter's COUNTER/BASE/HEARTBEAT registers as /dev/tkemp-counter"
LICENSE = "GPL-2.0-only"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/GPL-2.0-only;md5=801f80980d171dd6425610833a22dbe6"

inherit module

SRC_URI = "file://Makefile \
           file://tkemp-counter.c \
          "

S = "${WORKDIR}"

RPROVIDES:${PN} += "kernel-module-tkemp-counter"