#
# release.mk - Makefile fragment for building releases
#
# Copyright (C) 2011-2024 The EmuTOS development team.
#
# Authors:
#  VRI      Vincent Rivière
#
# This file is distributed under the GPL, version 2 or at your
# option any later version.  See doc/license.txt for details.
#

#
# This file contains the targets used to build the release archives.
# It is included from the main Makefile.
#
# Each archive is produced by starting from one of the configurations in
# configs/, so what is released is exactly what "make <name>_defconfig &&
# make" produces.
#

# This subset of the doc directory will be included in all the binary archives.
# Historical EmuTOS documents deliberately remain in the source tree only.
DOCFILES = doc/ptos.txt doc/status.txt doc/native-targets.txt doc/license.txt

# The archives will be placed into this directory
RELEASE_DIR = release-archives

# Build the image described by the configuration $(1), for the default
# country of that configuration.
define build-config
$(MAKE) distclean && $(MAKE) $(1)_defconfig && $(MAKE)
endef

# Assemble the pTOS documentation of an archive and convert it to DOS line
# endings.  Per-target EmuTOS release notes are historical records, not pTOS
# release documentation.
define copy-docs
cp readme_ptos.txt $(1)/readme.txt && mkdir $(1)/doc && \
cp $(DOCFILES) $(1)/doc && find $(1) -name '*.txt' -exec unix2dos '{}' ';'
endef

.PHONY: release-clean
release-clean:
	rm -rf $(RELEASE_DIR)

.PHONY: release-mkdir
release-mkdir:
	mkdir $(RELEASE_DIR)

.PHONY: release-src
RELEASE_SRC = ptos-src-$(VERSION)
release-src:
	mkdir $(RELEASE_DIR)/$(RELEASE_SRC)
	cp -R $(filter-out . .. .git $(RELEASE_DIR), $(shell echo * .*)) $(RELEASE_DIR)/$(RELEASE_SRC)
	find $(RELEASE_DIR)/$(RELEASE_SRC) -type d -exec chmod 755 '{}' ';'
	find $(RELEASE_DIR)/$(RELEASE_SRC) -type f -exec chmod 644 '{}' ';'
	find $(RELEASE_DIR)/$(RELEASE_SRC) -type f -name '*.sh' -exec chmod 755 '{}' ';'
	find $(RELEASE_DIR)/$(RELEASE_SRC) -type f -name '*.py' -exec chmod 755 '{}' ';'
	tar -C $(RELEASE_DIR) --owner=0 --group=0 -zcf $(RELEASE_DIR)/$(RELEASE_SRC).tar.gz $(RELEASE_SRC)
	rm -r $(RELEASE_DIR)/$(RELEASE_SRC)

# Each ROM needs the loader and shell built for its own CPU and ABI.
MMU_ROM_PROFILES = falcon-aspace falcon-aspace040 amiga-aspace amiga-aspace040
MMU_ROM_ARCHIVES = $(addprefix release-,$(MMU_ROM_PROFILES))
.PHONY: $(MMU_ROM_ARCHIVES)
$(MMU_ROM_ARCHIVES): release-%:
	$(call build-config,$*)
	$(MAKE) orthotos-boot-files
	mkdir -p $(RELEASE_DIR)/ptos-$*-$(VERSION)
	cp $(if $(filter amiga-%,$*),ptos-amiga.rom,ptos512k.img) $(RELEASE_DIR)/ptos-$*-$(VERSION)/
	cp cli/emucon.tos $(RELEASE_DIR)/ptos-$*-$(VERSION)/EMUCON.TOS
	mkdir -p $(RELEASE_DIR)/ptos-$*-$(VERSION)/GEMSYS/LIB/M68K
	cp obj/ldso/runtime/GEMSYS/LIB/M68K/LD.SO obj/ldso/runtime/GEMSYS/LIB/M68K/LIBCMPT.SO $(RELEASE_DIR)/ptos-$*-$(VERSION)/GEMSYS/LIB/M68K/
	cp -R obj/orthotos-root/BIN configs/m68k/PTOS.INI $(RELEASE_DIR)/ptos-$*-$(VERSION)/
	$(call copy-docs,$(RELEASE_DIR)/ptos-$*-$(VERSION))
	cd $(RELEASE_DIR) && zip -9 -rm ptos-$*-$(VERSION).zip ptos-$*-$(VERSION)

.PHONY: release-raspi-resources
# The external EmuCON (CONF_WITH_CLI) is an ARM program, the same for every
# Pi: the one the last build of this tree left in cli/, or RASPI_EMUCON=<file>
# (the CI job that assembles the SD card from the artifacts of the kernel builds
# has no build tree).  "make release%" does not read the configuration, so the
# file cannot be a prerequisite of its own rule.
RASPI_EMUCON ?= cli/emucon.tos
release-raspi-resources:
	@if [ -z '$(DEST)' ]; then \
	  echo 'DEST is not set; usage: make release-raspi-resources DEST=<archive-dir>' >&2; \
	  exit 1; \
	fi
	mkdir -p $(DEST)
	@if [ ! -f '$(RASPI_EMUCON)' ]; then \
	  echo '$(RASPI_EMUCON) not found: build a Raspberry Pi configuration first, or set RASPI_EMUCON' >&2; \
	  exit 1; \
	fi
	cp $(RASPI_EMUCON) $(DEST)/EMUCON.TOS
	# Opts every shipped Pi 1/2/3 card in to the legacy fake_vsync_isr
	# vblank interrupt CONF_WITH_RASPI_VSYNC_IRQ (bios/raspi_vsync.c) can
	# use for real vsync-driven VBL -- scoped off Pi 4 by the file itself,
	# and harmless where the firmware doesn't support it either way, see
	# bios/raspi-config.txt and doc/readme-raspi.md.
	cp bios/raspi-config.txt $(DEST)/config.txt
	# Like copy-docs, but readme.txt is rendered from Markdown with Atari
	# VT52 escapes (tools/md2atari.py) instead of a plain doc/readme-*.txt,
	# CRLF line endings included -- unix2dos refuses those escape bytes as
	# "binary", so it cannot do that part for us here.
	$(PYTHON) tools/md2atari.py doc/readme-raspi.md readme_ptos.txt >$(DEST)/readme.txt
	mkdir -p $(DEST)/doc
	cp $(DOCFILES) $(DEST)/doc
	find $(DEST)/doc -name '*.txt' -exec unix2dos '{}' ';'

.PHONY: release-emucon
RELEASE_EMUCON = $(RELEASE_DIR)/emucon
release-emucon:
	$(MAKE) distclean
	$(MAKE) -C cli
	mkdir $(RELEASE_EMUCON)
	cp cli/emucon.tos cli/readme.txt $(RELEASE_EMUCON)
	unix2dos $(RELEASE_EMUCON)/readme.txt
	cd $(RELEASE_DIR) && zip -9 -r ptos-emucon-$(VERSION).zip emucon
	rm -r $(RELEASE_EMUCON)

# Main goal to build a full release distribution
.PHONY: release
.NOTPARALLEL: release
release: distclean release-clean release-mkdir \
  release-src $(MMU_ROM_ARCHIVES) release-emucon
	$(MAKE) distclean
	@echo '# Packages successfully generated inside $(RELEASE_DIR)'
