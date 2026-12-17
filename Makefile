# NickelHook is a pinned upstream submodule. Project packaging uses build/.
include NickelHook/NickelHook.mk

override LIBRARY  := libkobrowse.so
override SOURCES  += src/bootstrap.cc
CORE := build/libkobrowse-core-v1.so
CORE_SOURCES := src/kobrowse.cc src/paste_job.cc src/zip_job.cc src/standby_guard.cc src/index_filter.cc src/zip_writer.cc src/zip_validator.cc src/zip_extract.cc src/brightness.cc src/native_keyboard.cc src/sleep_lifecycle.cc
CORE_MOCS := src/native_keyboard.moc src/sleep_lifecycle.moc
CORE_OBJECTS := $(CORE_SOURCES:.cc=.o) $(CORE_MOCS:%=%.o) build/markdown_fonts.o
override GENERATED += $(CORE) $(CORE_OBJECTS) $(CORE_MOCS) build/markdown_fonts.cc
override PKGCONF  += Qt5Widgets
override LDFLAGS  += -lz
KOBROWSE_BUILD_NUMBER ?= local
KOBROWSE_BUILD_COMMIT ?= unknown
override CXXFLAGS += -Wall -Wextra -Wno-missing-field-initializers
override CXXFLAGS += -DKOBROWSE_BUILD_NUMBER=\"$(KOBROWSE_BUILD_NUMBER)\" -DKOBROWSE_BUILD_COMMIT=\"$(KOBROWSE_BUILD_COMMIT)\"
override SKIPCONFIGURE += package
override KOBOROOT += $(CORE):/mnt/onboard/.adds/kobrowse/lib/libkobrowse-core-v1.so
override KOBOROOT += res/nm_kobrowse:/mnt/onboard/.adds/nm/kobrowse
override KOBOROOT += build/kobrowse_en.qm:/mnt/onboard/.adds/kobrowse/i18n/kobrowse_en.qm
override KOBOROOT += build/version:/mnt/onboard/.adds/kobrowse/version
override KOBOROOT += res/uninstall_marker:/mnt/onboard/.adds/kobrowse/uninstall

include NickelHook/NickelHook.mk

all: $(CORE)
$(CORE): $(CORE_OBJECTS)
	mkdir -p build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -shared -Wl,-Bsymbolic-functions -Wl,-soname,$(notdir $@) -o $@ $^ $(LDFLAGS)
$(CORE_SOURCES:.cc=.o): %.o: %.cc
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -fPIC -fvisibility=hidden -DKOBROWSE_CORE -MMD -MP -c $< -o $@
$(CORE_MOCS:%=%.o): %.moc.o: %.moc
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -fPIC -xc++ -c $< -o $@
$(CORE_MOCS): %.moc: %.h
	$(MOC) $< -o $@
build/markdown_fonts.cc: res/markdown_fonts.qrc $(wildcard res/fonts/*)
	mkdir -p build
	$(RCC) -name markdown_fonts $< -o $@
build/markdown_fonts.o: build/markdown_fonts.cc
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -fPIC -fvisibility=hidden -c $< -o $@
-include $(CORE_SOURCES:.cc=.d)

# Run after a fresh build. User configuration is not included.
package:
	mkdir -p build
	printf '%s\n' "$(KOBROWSE_BUILD_NUMBER)" > build/version
	tar cvzf build/KoboRoot.tgz --show-transformed --owner=0 --group=0 --numeric-owner --mode=0644 $(foreach file,$(KOBOROOT),--transform="s,$(word 1,$(subst :, ,$(file))),.$(word 2,$(subst :, ,$(file))),") $(foreach file,$(KOBOROOT),$(word 1,$(subst :, ,$(file))))

.PHONY: package
