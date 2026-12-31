// SPDX-License-Identifier: GPL-3.0-or-later
// Local to a SIFT instance. All views expire before the lock is released.
// On macOS unmap the large region on destruction so concurrent registration
// stages never depend on the allocator purging its cache of large blocks.
class MoonSiftWorkspace
{
    float *data = nullptr;
    size_t bytes = 0;

    void release()
    {
#ifdef __APPLE__
        if (data) munmap(data, bytes);
#else
        fastFree(data);
#endif
        data = nullptr;
        bytes = 0;
    }

public:
    Mutex gate;
    MoonSiftWorkspace() = default;
    MoonSiftWorkspace(const MoonSiftWorkspace &) = delete;
    MoonSiftWorkspace &operator=(const MoonSiftWorkspace &) = delete;
    ~MoonSiftWorkspace() { release(); }

    bool reserve(size_t pixels, bool split)
    {
        if (pixels > SIZE_MAX / (6 * sizeof(float))) return false;
        const size_t size = (6 * pixels - (split ? pixels / 2 : 0)) * sizeof(float);
        if (bytes >= size) return true;
        release();
#ifdef __APPLE__
        void *memory = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (memory == MAP_FAILED) return false;
        data = static_cast<float *>(memory);
#else
        data = static_cast<float *>(fastMalloc(size));
#endif
        bytes = size;
        return true;
    }

    Mat plane(Size shape, size_t offset)
    {
        CV_Assert(offset + size_t(shape.width) * shape.height <= bytes / sizeof(float));
        return Mat(shape, CV_32FC1, data + offset);
    }
};
