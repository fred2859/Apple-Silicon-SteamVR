CPPFLAGS += -Iinclude -I../../include -I../pico/include -I../settings/include
CXXFLAGS ?= -O2
flags := -std=c++20 -Wall -Wextra -Wpedantic -Wconversion -pthread
build := .build
library := $(build)/libsteamvr_cloud_settings_ui.a
objects := $(addprefix $(build)/,model.o overlay.o storage.o preview.o wire.o)
test_binary := $(build)/settings_ui_tests
settings := $(build)/settings.o

.PHONY: all test mac-app mac-run clean
all: $(library)

test: $(test_binary)
	./$(test_binary)

$(library): $(objects)
	$(AR) rcs $@ $^

$(test_binary): $(build)/test_ui.o $(library) $(settings)
	$(CXX) $(CXXFLAGS) $(flags) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(build)/%.o: src/%.cpp | $(build)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(flags) -MMD -MP -c $< -o $@

$(settings): ../settings/src/settings.cpp | $(build)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(flags) -MMD -MP -c $< -o $@

$(build)/test_ui.o: tests/test_ui.cpp | $(build)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(flags) -MMD -MP -c $< -o $@

$(build):
	mkdir -p $@

app := $(build)/RouteConsole.app
mac-app:
	@test "$$(uname -s)" = Darwin || { echo 'mac-app requires macOS with Xcode Command Line Tools'; exit 1; }
	mkdir -p $(app)/Contents/MacOS
	cp apple/Info.plist $(app)/Contents/Info.plist
	xcrun --sdk macosx clang++ $(CPPFLAGS) -std=c++20 -O2 -arch arm64 -mmacosx-version-min=13.0 -fobjc-arc -pthread -framework AppKit -framework Foundation src/model.cpp src/overlay.cpp src/storage.cpp src/preview.cpp src/wire.cpp ../settings/src/settings.cpp apple/main.mm -o $(app)/Contents/MacOS/RouteConsole

mac-run: mac-app
	open $(app)

clean:
	$(RM) -r $(build)

-include $(objects:.o=.d) $(settings:.o=.d) $(build)/test_ui.d
