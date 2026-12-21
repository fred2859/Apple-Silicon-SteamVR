BUILD_DIR ?= .build
PINNED_HEADERS ?= $(BUILD_DIR)/headers
WARNINGS = -Wall -Wextra -Werror
PROGRAMS = probe_openvr_client probe_openvr_fntable probe_openvr_driver test_openxr_negotiation

.PHONY: test fetch verify

test: verify $(addprefix $(BUILD_DIR)/,$(PROGRAMS))
	@set -e; for program in $(PROGRAMS); do "$(abspath $(BUILD_DIR))/$$program"; echo "$$program passed"; done

fetch:
	sh ./fetch_headers.sh "$(PINNED_HEADERS)"

verify:
	@cd "$(PINNED_HEADERS)" && if command -v sha256sum >/dev/null; then \
		sha256sum -c "$(CURDIR)/headers.sha256"; else shasum -a 256 -c "$(CURDIR)/headers.sha256"; fi

$(BUILD_DIR):
	mkdir -p "$@"

$(BUILD_DIR)/probe_openvr_client: probe_openvr_client.cpp $(PINNED_HEADERS)/openvr-1.14.15/openvr.h | $(BUILD_DIR) verify
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(WARNINGS) -std=c++20 -isystem "$(PINNED_HEADERS)/openvr-1.14.15" "$<" -o "$@"

$(BUILD_DIR)/probe_openvr_fntable: probe_openvr_fntable.c $(PINNED_HEADERS)/openvr-1.14.15/openvr_capi.h | $(BUILD_DIR) verify
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -std=c11 -isystem "$(PINNED_HEADERS)/openvr-1.14.15" "$<" -o "$@"

$(BUILD_DIR)/probe_openvr_driver: probe_openvr_driver.cpp $(PINNED_HEADERS)/openvr-1.26.7/openvr_driver.h | $(BUILD_DIR) verify
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(WARNINGS) -std=c++20 -isystem "$(PINNED_HEADERS)/openvr-1.26.7" "$<" -o "$@"

$(BUILD_DIR)/test_openxr_negotiation: test_openxr_negotiation.cpp openxr_negotiation.cpp openxr_negotiation.hpp \
	$(wildcard $(PINNED_HEADERS)/openxr-1.1.46/openxr/*.h) | $(BUILD_DIR) verify
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(WARNINGS) -UNDEBUG -std=c++20 -isystem "$(PINNED_HEADERS)/openxr-1.1.46" \
		test_openxr_negotiation.cpp openxr_negotiation.cpp -o "$@"
