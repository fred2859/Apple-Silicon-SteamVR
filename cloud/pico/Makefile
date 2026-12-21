CPPFLAGS += -Iinclude -I../../include
CXXFLAGS += -std=c++20 -Wall -Wextra -Wpedantic -Werror -pthread
LDLIBS += -pthread

ifeq ($(shell uname -s),Darwin)
LDLIBS += -framework VideoToolbox -framework CoreMedia
endif

build = .build
objects = $(build)/inventory.o $(build)/session.o $(build)/apple_video.o
library = $(build)/libsteamvr_pico.a
test_program = $(build)/test_pico

.PHONY: all test clean
all: $(library)

test: $(test_program)
	$(test_program)

$(library): $(objects)
	$(AR) rcs $@ $^

$(test_program): $(build)/test_pico.o $(library)
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(build)/%.o: src/%.cpp | $(build)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(build)/test_pico.o: tests/test_pico.cpp | $(build)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(build):
	mkdir -p $@

clean:
	$(RM) -r $(build)

-include $(objects:.o=.d) $(build)/test_pico.d
