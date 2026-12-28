IMAGE_INSTALL:append = " counter-overlay kernel-module-tkemp-counter tkemp-counter-load counter-poll-loop"

# Keep root's empty-password login working across a reflash: the vendor
# local.conf sets EXTRA_USERS_PARAMS="passwd-expire root;", which writes
# lastchg=0 into /etc/shadow.  OpenSSH treats that as an expired password
# (auth_shadow_pwexpired -> auth_restrict_session) and the console login
# forces a password change.  Our hosts rely on passwordless root SSH.
EXTRA_USERS_PARAMS:remove = "passwd-expire root;"
