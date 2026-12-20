CPPFLAGS += -I../include -Icore/include -Ipico/include -Isettings/include
WARNINGS = -Wall -Wextra -Werror

.PHONY: test core pico settings timing integration oracles abi

test: integration timing oracles

core:
	$(MAKE) -C core test
pico:
	$(MAKE) -C pico test
settings:
	$(MAKE) -C settings test
timing:
	$(MAKE) -C timing test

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
