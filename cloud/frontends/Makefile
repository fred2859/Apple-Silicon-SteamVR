.DEFAULT_GOAL := native
BUILD_DIR ?= .build
PINNED_HEADERS ?= $(abspath ../abi/.build/headers)
OPENVR_HEADERS := $(PINNED_HEADERS)/openvr-1.14.15
OPENXR_HEADERS := $(PINNED_HEADERS)/openxr-1.1.46
CXXFLAGS ?= -O2
COMPILE = $(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=c++20 -Wall -Wextra -Werror -pthread
ifeq ($(shell uname -s),Darwin)
SUFFIX := dylib
ARCH := -arch arm64 -mmacosx-version-min=13.0
SHARED := -dynamiclib
INSTALL_NAME = -Wl,-install_name,@rpath/$(notdir $@)
OPENXR_LOADER ?= libopenxr_loader.dylib
DL_LIB :=
else
SUFFIX := so
SHARED := -shared
OPENXR_LOADER ?= libopenxr_loader.so.1
DL_LIB := -ldl
endif
LIBVR := $(BUILD_DIR)/libopenvr_api.$(SUFFIX)
LIBXR := $(BUILD_DIR)/libasvr_openxr.$(SUFFIX)
OPENXR_PIN_FILES := $(wildcard $(OPENXR_HEADERS)/openxr/*.h)
OPENVR_PIN_FILES := $(wildcard $(OPENVR_HEADERS)/*.h)

.PHONY: fetch native verify test loader-test

fetch:
	$(MAKE) -C ../abi fetch PINNED_HEADERS="$(PINNED_HEADERS)"

verify:
	$(MAKE) -C ../abi verify PINNED_HEADERS="$(PINNED_HEADERS)"

native: verify $(LIBVR) $(LIBXR) $(BUILD_DIR)/asvr_openxr.json

$(BUILD_DIR):
	mkdir -p "$@"

$(LIBVR): openvr_frontend.cpp openvr_frontend.hpp $(OPENVR_PIN_FILES) Makefile | $(BUILD_DIR) verify
	$(COMPILE) $(ARCH) -DVR_API_EXPORT -isystem "$(OPENVR_HEADERS)" -fPIC -fvisibility=hidden \
		$(SHARED) $(INSTALL_NAME) "$<" $(LDFLAGS) -o "$@"

$(LIBXR): openxr_runtime.cpp openxr_backend.hpp ../abi/openxr_negotiation.cpp ../abi/openxr_negotiation.hpp $(OPENXR_PIN_FILES) Makefile | $(BUILD_DIR) verify
	$(COMPILE) $(ARCH) -isystem "$(OPENXR_HEADERS)" -fPIC -fvisibility=hidden \
		$(SHARED) $(INSTALL_NAME) openxr_runtime.cpp ../abi/openxr_negotiation.cpp $(LDFLAGS) -o "$@"

$(BUILD_DIR)/asvr_openxr.json: write_runtime_manifest.py Makefile | $(BUILD_DIR)
	python3 "$<" "./$(notdir $(LIBXR))" "$@"

$(BUILD_DIR)/test_openvr: test_openvr.cpp openvr_frontend.hpp test_library.hpp $(OPENVR_PIN_FILES) Makefile | $(BUILD_DIR) verify
	$(COMPILE) $(ARCH) -UNDEBUG -isystem "$(OPENVR_HEADERS)" "$<" $(LDFLAGS) $(DL_LIB) -o "$@"

$(BUILD_DIR)/test_openxr: test_openxr.cpp openxr_backend.hpp test_library.hpp $(OPENXR_PIN_FILES) Makefile | $(BUILD_DIR) verify
	$(COMPILE) $(ARCH) -UNDEBUG -isystem "$(OPENXR_HEADERS)" "$<" $(LDFLAGS) $(DL_LIB) -o "$@"

test: native $(BUILD_DIR)/test_openvr $(BUILD_DIR)/test_openxr
	"$(abspath $(BUILD_DIR))/test_openvr" "$(abspath $(LIBVR))"
	"$(abspath $(BUILD_DIR))/test_openxr" direct "$(abspath $(LIBXR))"
	"$(abspath $(BUILD_DIR))/test_openxr" backend "$(abspath $(LIBXR))"

loader-test: native $(BUILD_DIR)/test_openxr
	mkdir -p "$(BUILD_DIR)/empty-layers"
	XR_RUNTIME_JSON="$(abspath $(BUILD_DIR)/asvr_openxr.json)" XR_API_LAYER_PATH="$(abspath $(BUILD_DIR))/empty-layers" \
		XR_ENABLE_API_LAYERS= "$(abspath $(BUILD_DIR))/test_openxr" loader "$(OPENXR_LOADER)"
