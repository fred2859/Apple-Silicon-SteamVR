// Test helper. Include after check().
struct FixtureSet {
    std::array<IOSurfaceRef, 3> surfaces{};
    std::array<mach_port_t, 3> rights{};

    FixtureSet(size_t width=16,size_t height=4) {
        const size_t row = IOSurfaceAlignProperty(kIOSurfaceBytesPerRow, width * 4);
        const size_t alloc = IOSurfaceAlignProperty(kIOSurfaceAllocSize, row * height);
        NSDictionary* properties = @{
            (__bridge NSString*)kIOSurfaceWidth : @(width),
            (__bridge NSString*)kIOSurfaceHeight : @(height),
            (__bridge NSString*)kIOSurfaceBytesPerElement : @4,
            (__bridge NSString*)kIOSurfaceBytesPerRow : @(row),
            (__bridge NSString*)kIOSurfaceAllocSize : @(alloc),
            (__bridge NSString*)kIOSurfacePixelFormat : @0x42475241,
        };
        for (size_t index = 0; index < surfaces.size(); ++index) {
            surfaces[index] = IOSurfaceCreate((__bridge CFDictionaryRef)properties);
            check(surfaces[index] != nullptr, "fixture private IOSurface");
            rights[index] = IOSurfaceCreateMachPort(surfaces[index]);
            check(MACH_PORT_VALID(rights[index]), "fixture send right");
        }
    }

    ~FixtureSet() { clear(); }
    FixtureSet(const FixtureSet&) = delete;
    FixtureSet& operator=(const FixtureSet&) = delete;

    void clear() {
        for (auto& right : rights) {
            if (MACH_PORT_VALID(right)) mach_port_deallocate(mach_task_self(), right);
            right = MACH_PORT_NULL;
        }
        for (auto& surface : surfaces) {
            if (surface) CFRelease(surface);
            surface = nullptr;
        }
    }
};

