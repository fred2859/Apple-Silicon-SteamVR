BUILD_DIR ?= .build
WARNINGS = -Wall -Wextra -Werror
INCLUDE = -I../../include

.PHONY: test apple

test: $(BUILD_DIR)/test_timing $(BUILD_DIR)/test_trace
	"$(abspath $(BUILD_DIR))/test_timing"
	"$(abspath $(BUILD_DIR))/test_trace"

apple: $(BUILD_DIR)/mach_clock.o

$(BUILD_DIR):
	mkdir -p "$@"

$(BUILD_DIR)/test_timing: timing.cpp timing.hpp test_timing.cpp ../../include/steamvr_cloud/contracts.hpp | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(WARNINGS) $(INCLUDE) -UNDEBUG -std=c++20 timing.cpp test_timing.cpp -o "$@"

$(BUILD_DIR)/test_trace: trace.cpp trace.hpp test_trace.cpp timing.cpp timing.hpp ../../include/steamvr_cloud/contracts.hpp | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(WARNINGS) $(INCLUDE) -UNDEBUG -std=c++20 timing.cpp trace.cpp test_trace.cpp -o "$@"

$(BUILD_DIR)/mach_clock.o: apple/mach_clock.cpp apple/mach_clock.hpp timing.hpp ../../include/steamvr_cloud/contracts.hpp | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(WARNINGS) $(INCLUDE) -std=c++20 -arch arm64 -c "$<" -o "$@"
