/* File selector and shell both enumerate the native short-name view. */
#ifndef LIBAES_DIRECTORY_ALIAS_H
#define LIBAES_DIRECTORY_ALIAS_H
long aes_open_alias(const char *path);
long aes_read_alias(long handle, char *name);
long aes_close_alias(long handle);
#endif
