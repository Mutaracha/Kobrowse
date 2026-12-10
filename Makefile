# NickelHook is a pinned upstream submodule. Project packaging uses build/.
include NickelHook/NickelHook.mk

override LIBRARY  := libkobrowse.so
override SOURCES  += src/kobrowse.cc src/paste_job.cc src/zip_job.cc src/standby_guard.cc src/index_filter.cc src/zip_writer.cc src/zip_validator.cc src/zip_extract.cc src/brightness.cc src/native_keyboard.cc src/sleep_lifecycle.cc
override MOCS     += src/native_keyboard.h src/sleep_lifecycle.h
override PKGCONF  += Qt5Widgets
override LDFLAGS  += -lz
KOBROWSE_BUILD_NUMBER ?= local
KOBROWSE_BUILD_COMMIT ?= unknown
override CXXFLAGS += -Wall -Wextra -Wno-missing-field-initializers
override CXXFLAGS += -DKOBROWSE_BUILD_NUMBER=\"$(KOBROWSE_BUILD_NUMBER)\" -DKOBROWSE_BUILD_COMMIT=\"$(KOBROWSE_BUILD_COMMIT)\"
override SKIPCONFIGURE += package
override KOBOROOT += res/nm_kobrowse:/mnt/onboard/.adds/nm/kobrowse
override KOBOROOT += build/kobrowse_en.qm:/mnt/onboard/.adds/kobrowse/i18n/kobrowse_en.qm
override KOBOROOT += res/uninstall_marker:/mnt/onboard/.adds/kobrowse/uninstall

include NickelHook/NickelHook.mk

# Run after a fresh build. User configuration is not included.
package:
	mkdir -p build
	tar cvzf build/KoboRoot.tgz --show-transformed --owner=0 --group=0 --numeric-owner --mode=0644 $(foreach file,$(KOBOROOT),--transform="s,$(word 1,$(subst :, ,$(file))),.$(word 2,$(subst :, ,$(file))),") $(foreach file,$(KOBOROOT),$(word 1,$(subst :, ,$(file))))

.PHONY: package
