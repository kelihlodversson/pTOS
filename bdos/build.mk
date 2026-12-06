#
# bdos/build.mk - objects making up GEMDOS
#

obj-y += directory.o bdosmain.o console.o fcbname.o fsbuf.o fsdir.o fsdrive.o fsfat.o fsglob.o \
	 fshand.o fsio.o fsmain.o fsopnclo.o iumem.o pgmfile.o kpgmld.o kproc.o osmem.o \
	 proc.o time.o umem.o
obj-$(ARCH_X86_64) += rwa.o launch.o
obj-$(CONF_WITH_ELF_LOADER) += elfld.o
obj-$(CONF_WITH_EXEC_REPLACE) += exec_replace.o
obj-$(CONF_WITH_BINFMT) += binfmt.o binfmt_rules.o
ifneq ($(CONF_WITH_BINFMT)$(CONF_WITH_LIBAES),)
obj-y += exec_path.o
endif
obj-$(CONF_WITH_BINFMT) += binfmt_args.o
# a process in an address space of its own: its entry, its switching
obj-$(CONF_WITH_PROCESS_ASPACES) += $(if $(or $(ARCH_ARM),$(ARCH_M68K)),uspaceasm.o uspace.o) $(if $(ARCH_M68K),fpuctx.o)
obj-$(CONF_WITH_USER_COPY) += uaccess.o
obj-$(CONF_WITH_FPOLL_TIME64) += fpoll.o process_fd.o
obj-$(CONF_WITH_SIGNALS) += ksignal.o
obj-$(CONF_WITH_USER_CALLBACKS) += user_callback.o callback_entry.o

# Ssystem() (bdos/ssystem.c) is needed by every non-m68k/ColdFire arch --
# see the comment in osif() (bdos/bdosmain.c).
obj-$(CONF_WITH_SSYSTEM) += ssystem.o
obj-$(CONF_WITH_KCALL) += kcall.o

# the file calls of kernel code (the scalable fonts' font files; Fopen() & co.
# of x86-64 kernel code)
ifneq ($(CONF_WITH_KCALL)$(CONF_WITH_VDI_SCALABLE_FONTS)$(CONF_WITH_ELF_SHARED)$(CONF_WITH_BINFMT),)
obj-y += kfile.o
endif
obj-$(CONF_WITH_KPROC) += mintproc.o
obj-$(CONF_WITH_MULTITHREADING) += clone.o clone_args.o
obj-$(CONF_WITH_FORK_CORE) += fork_parent.o
obj-$(CONF_WITH_USER_ASPACE) += cdis_service.o fsclose.o kaspace.o kthread.o proc_clone.o process_observer.o thread_startup.o
obj-$(CONF_WITH_PROCESS_FILES) += process_files.o
obj-$(CONF_WITH_GEMDOS_SHUTDOWN) += xshutdown.o
ifneq ($(CONF_WITH_GEMDOS_SYNC)$(CONF_WITH_GEMDOS_SHUTDOWN),)
obj-y += xsync.o
endif

# The kernel shares only load-plan validation and stack construction with
# ld.so, never its metadata resolver, relocation engine or dependency graph.
obj-$(CONF_WITH_ELF_SHARED) += elfinterp.o elfimage.o elfimageabi.o
obj-y += launch_args.o
obj-$(CONF_WITH_ELF_LOADER) += elfstartup.o
ifeq ($(CONF_WITH_LEGACY_ELF_ARGS),y)
obj-y += argv_legacy.o
endif

obj/elfimage.o: lib/ldso/image_plan.c lib/ldso/image.h $(AUTOCONF_H)
	$(CC) $(CFLAGS) -Ilib/ldso -MMD -MP -c $< -o $@
ELFIMAGE_ABI-$(ARCH_X86_64) = lib/ldso/arch/x32/image_abi.c
ELFIMAGE_ABI-$(ARCH_ARM) = lib/ldso/arch/arm/image_abi.c
ELFIMAGE_ABI-$(ARCH_M68K) = lib/ldso/arch/m68k/image_abi.c
obj/elfimageabi.o: $(ELFIMAGE_ABI-y) lib/ldso/image.h $(AUTOCONF_H)
	$(CC) $(CFLAGS) -Ilib/ldso -MMD -MP -c $< -o $@
obj/elfstartup.o: lib/ldso/startup.c lib/ldso/startup.h $(AUTOCONF_H)
	$(CC) $(CFLAGS) -Ilib/ldso -MMD -MP -c $< -o $@

obj-$(CONF_WITH_MMAP) += fileback.o

# Native kernel tasks for external libaes, independent of kernel AES.
obj-$(CONF_WITH_MULTITHREADING) += kowner.o process_exec.o native_sched.o sched_lifetime.o native_sched_entry.o kthread_context.o $(if $(ARCH_X86_64),thread_startup_x32.o interrupt_user.o,thread_startup32.o interrupt_user.o) thread_return.o
obj-$(CONF_WITH_X86_64_MEMTEST) += process_exec_request.o
obj-$(CONF_WITH_SHARED_VM_PEXEC) += shared_vm_exec.o
obj-$(CONF_WITH_IRQ_RESTART) += interrupt_restart.o

# Native ownership assertions, using only existing memory/rollback test gates.
ifeq ($(CONF_WITH_MULTITHREADING),y)
ifneq ($(filter y,$(CONF_WITH_EXIT_HANDOFF_TEST) $(CONF_WITH_X86_64_MEMTEST)),)
obj-y += region_selftest.o
endif
endif

ifeq ($(CONF_WITH_CUIS),y)
obj-$(CONF_WITH_CDIS_SURFACES) += cdis_compose.o
endif
