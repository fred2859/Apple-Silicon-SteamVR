CXX ?= c++
AR ?= ar
BUILD_DIR ?= .build
CPPFLAGS += -Iinclude -I../../include
CXXFLAGS ?= -O2 -g
CXXFLAGS += -std=c++20 -Wall -Wextra -Wpedantic -Werror -pthread

core_objects := $(addprefix $(BUILD_DIR)/,wire.o service.o pose_ring.o shared_region.o)
library := $(BUILD_DIR)/libsteamvr_cloud_core.a
tests := $(BUILD_DIR)/core_test $(BUILD_DIR)/pose_ring_test $(BUILD_DIR)/shared_region_test

.PHONY: all test apple clean
all: $(library)

$(BUILD_DIR):
	mkdir -p $@

$(BUILD_DIR)/%.o: src/%.cpp | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(library): $(core_objects)
	$(AR) rcs $@ $^

$(tests): $(BUILD_DIR)/%: tests/%.cpp $(library)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -UNDEBUG -MMD -MP $< $(library) $(LDFLAGS) $(LDLIBS) -o $@

test: $(tests)
	@set -e; for program in $(tests); do "$$program"; done

ifeq ($(shell uname -s),Darwin)
apple: $(BUILD_DIR)/iosurface_right.o
else
apple:
	@printf '%s\n' 'The IOSurface adapter requires the Apple SDK.' >&2
	@exit 1
endif

clean:
	$(RM) $(core_objects) $(core_objects:.o=.d) $(library) $(tests) $(addsuffix .d,$(tests)) \
		$(BUILD_DIR)/iosurface_right.o $(BUILD_DIR)/iosurface_right.d

-include $(core_objects:.o=.d) $(addsuffix .d,$(tests)) $(BUILD_DIR)/iosurface_right.d
