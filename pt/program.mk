# Native pt/login.app using the same runtime and AES bindings as EmuDesk.
LOGIN_APP = pt/login.app

$(LOGIN_APP): $(PTLIBC_CRT) pt/login.c pt/accounts.c pt/crypt_sha512.c pt/accounts.h bios/boot_logo.h obj/version.c $(LIBAES_BINDINGS) obj/libaes/libaes.so $(PTLIBC_SHARED_DIR)/libc.so $(AUTOCONF_H)
	$(LDSO_CC) $(LDSO_APP_LDFLAGS) $(LDSO_CLIENT_CFLAGS) -Ilib/gemlib/ptos -Iinclude -Iobj \
	  -o $@ $(filter %.c %.o %.a,$^) -Lobj/libaes -laes $(PTLIBC_LINK) -lgcc
