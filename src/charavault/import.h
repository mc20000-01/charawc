#ifndef CHARAVAULT_IMPORT_H
#define CHARAVAULT_IMPORT_H

#include "vault.h"

/* Import entries from a KeepassXC CSV export (or .kdbx via keepassxc-cli).
 * Returns 0 on success. */
int charavault_import_keepass_file(Vault *v, const char *path, const char *keepass_password, int *imported, int *skipped, int *titles_empty, char **err);
void charavault_print_import_report(Vault *v, int imported, int skipped, int titles_empty);

#endif
