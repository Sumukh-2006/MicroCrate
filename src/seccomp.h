#ifndef SECCOMP_H
#define SECCOMP_H

/* Installs the system call filter. It stays for good, across fork and exec.
 * Needs PR_SET_NO_NEW_PRIVS. Safe to call between clone and exec. */
int seccomp_install(void);

#endif
