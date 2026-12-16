export CONAN_HOME ?= $(CURDIR)/.conan2

CONAN ?= conan
MESON ?= meson
BUILD_DIR ?= build
ASAN_DIR ?= build-asan
RELEASE_DIR ?= build-release

.PHONY: lock deps setup build test asan release migrate clean distclean

define ensure_conan_profile
	@if [ ! -f "$(CONAN_HOME)/profiles/default" ]; then \
		$(CONAN) profile detect; \
	fi
endef

define meson_configure
	@if [ -f "$(1)/build.ninja" ]; then \
		$(MESON) setup $(1) --native-file $(BUILD_DIR)/conan_meson_native.ini -Dc_std=c23 $(2) --reconfigure; \
	else \
		$(MESON) setup $(1) --native-file $(BUILD_DIR)/conan_meson_native.ini -Dc_std=c23 $(2); \
	fi
endef

lock:
	$(call ensure_conan_profile)
	$(CONAN) lock create . --lockfile-out=conan.lock

deps:
	$(call ensure_conan_profile)
	$(CONAN) install . --lockfile=conan.lock --output-folder=$(BUILD_DIR) --build=missing

$(BUILD_DIR)/conan_meson_native.ini: conanfile.txt
	@$(MAKE) deps

$(BUILD_DIR)/build.ninja: $(BUILD_DIR)/conan_meson_native.ini meson.build
	$(call meson_configure,$(BUILD_DIR),-Dbuildtype=debugoptimized)
	ln -sfn $(BUILD_DIR)/compile_commands.json compile_commands.json

setup: $(BUILD_DIR)/build.ninja

build: setup
	$(MESON) compile -C $(BUILD_DIR)

test: build
	$(MESON) test -C $(BUILD_DIR) --print-errorlogs

ASAN_FLAGS := -Dbuildtype=debug -Db_sanitize=address,undefined
RELEASE_FLAGS := -Dbuildtype=release -Db_lto=true

asan: $(BUILD_DIR)/conan_meson_native.ini meson.build
	$(call meson_configure,$(ASAN_DIR),$(ASAN_FLAGS))
	$(MESON) test -C $(ASAN_DIR) --print-errorlogs

release: $(BUILD_DIR)/conan_meson_native.ini meson.build
	$(call meson_configure,$(RELEASE_DIR),$(RELEASE_FLAGS))
	$(MESON) compile -C $(RELEASE_DIR)

migrate: build
	./$(BUILD_DIR)/rinha_server --migrate

clean:
	rm -rf $(BUILD_DIR) $(ASAN_DIR) $(RELEASE_DIR) compile_commands.json

distclean: clean
	rm -rf $(CONAN_HOME)
