CPPFLAGS += -Iinclude -I../../include
CXXFLAGS ?= -O2
compile_flags := -std=c++20 -Wall -Wextra -Wpedantic -Wconversion -pthread
build := .build
sources := $(build)/settings.o
library := $(build)/libsteamvr_cloud_settings.a
binary := $(build)/settings_tests

.PHONY: all test clean
all: $(library)

test: $(binary)
	./$(binary)

$(library): $(sources)
	$(AR) rcs $@ $^

$(binary): $(build)/settings_tests.o $(library)
	$(CXX) $(CXXFLAGS) $(compile_flags) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(build)/%.o: src/%.cpp | $(build)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(compile_flags) -MMD -MP -c $< -o $@

$(build)/settings_tests.o: tests/settings_tests.cpp | $(build)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(compile_flags) -MMD -MP -c $< -o $@

$(build):
	mkdir -p $@

clean:
	$(RM) -r $(build)

-include $(sources:.o=.d) $(build)/settings_tests.d
