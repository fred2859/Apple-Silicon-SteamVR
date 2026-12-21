CPPFLAGS += -I../include -Icore/include -Ipico/include -Isettings/include
WARNINGS = -Wall -Wextra -Werror

.PHONY: test core pico settings timing integration oracles abi darwin-ipc metal settings-ui settings-overlay frontends loader

test: integration timing oracles darwin-ipc metal settings-ui settings-overlay

core:
	$(MAKE) -C core test
pico:
	$(MAKE) -C pico test
settings:
	$(MAKE) -C settings test
timing:
	$(MAKE) -C timing test
darwin-ipc:
	$(MAKE) -C darwin-ipc test
metal:
	$(MAKE) -C metal test
settings-ui:
	$(MAKE) -C settings-ui test
settings-overlay:
	$(MAKE) -C settings-overlay test

integration: core pico settings
	mkdir -p .build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(WARNINGS) -UNDEBUG -std=c++20 -pthread integration_test.cpp timing/timing.cpp \
		core/.build/libsteamvr_cloud_core.a pico/.build/libsteamvr_pico.a \
		settings/.build/libsteamvr_cloud_settings.a $(LDFLAGS) $(LDLIBS) -o .build/integration_test
	./.build/integration_test

oracles:
	cd ../tools/steamvr_timing_offline && python3 -B -m unittest
	cd ../tools/steamvr_pico_oracle && python3 -B -m unittest
	cd ../tools/steamvr_direct_lifecycle && python3 -B -m unittest

abi:
	$(MAKE) -C abi fetch
	$(MAKE) -C abi test

frontends:
	$(MAKE) -C frontends fetch
	$(MAKE) -C frontends test

loader:
	$(MAKE) -C frontends loader-test
