#pragma once

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>

class TestLibrary {
public:
    explicit TestLibrary(const char* path, int scope = RTLD_LOCAL)
        : library_(dlopen(path, RTLD_NOW | scope)) {
        if (library_ == nullptr) {
            std::fprintf(stderr, "%s\n", dlerror());
            std::exit(1);
        }
    }

    TestLibrary(const TestLibrary&) = delete;
    TestLibrary& operator=(const TestLibrary&) = delete;

    ~TestLibrary() { dlclose(library_); }

    template <typename Function>
    Function symbol(const char* name) const {
        const auto result = reinterpret_cast<Function>(dlsym(library_, name));
        if (result == nullptr) {
            std::fprintf(stderr, "%s\n", dlerror());
            std::exit(1);
        }
        return result;
    }

private:
    void* library_;
};
