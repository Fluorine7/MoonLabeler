// SPDX-License-Identifier: GPL-3.0-or-later
// A single octave. Adjacent differences need no backing images. Access by
// coordinates also covers candidates moving across rows during refinement.
class MoonDifference
{
protected:
    const Mat &lo, &hi;
public:
    const int cols, rows;
    MoonDifference(const std::vector<Mat> &g, int i)
        : lo(g[i]), hi(g[i+1]), cols(lo.cols), rows(lo.rows) {}
    template<class T> T at(int r, int c) const
    {
        return hi.at<T>(r,c) - lo.at<T>(r,c);
    }
    template<class T> struct Row {
        const T *a, *b;
        T operator[](int i) const { return b[i]-a[i]; }
    };
    template<class T> Row<T> ptr(int r) const
    {
        return {lo.ptr<T>(r),hi.ptr<T>(r)};
    }
};

// Only an upper neighbour can read the half-height final layer. Preserve
// the direct access above for all other samples in the interpolation loop.
class MoonUpperDifference : public MoonDifference
{
    int first = 0;
    const float *kernel = nullptr;

    // A Newton step may move by more than the halo. Reconstruct just that
    // sample from layer four using the exact row and column summation order.
    float outside(int r, int c) const
    {
        const int radius = 13;
        float row[2*radius+1];
        int column[2*radius+1];
        for (int x = 0; x <= 2*radius; ++x)
            column[x] = borderInterpolate(c+x-radius, cols, BORDER_REFLECT_101);
        for (int y = 0; y <= 2*radius; ++y)
        {
            const int yy = borderInterpolate(r+y-radius, rows, BORDER_REFLECT_101);
            const float *p = lo.ptr<float>(yy);
            float sum = kernel[0]*p[column[0]];
            for (int x = 1; x <= 2*radius; ++x)
                sum += kernel[x]*p[column[x]];
            row[y] = sum;
        }
        float sum = kernel[radius]*row[radius] + 0.f;
        for (int i = 1; i <= radius; ++i)
            sum += kernel[radius+i]*(row[radius+i]+row[radius-i]);
        return sum;
    }
public:
    MoonUpperDifference(const std::vector<Mat> &g, int i)
        : MoonDifference(g,i)
    {
        if (hi.rows != lo.rows)
        {
            first = int((g.back().data - lo.data) / lo.step[0]);
            kernel = g[6].ptr<float>();
        }
    }
    template<class T> T at(int r, int c) const
    {
        const T value = unsigned(r-first) < unsigned(hi.rows) ? hi.at<T>(r-first,c) : outside(r,c);
        return value - lo.at<T>(r,c);
    }
    template<class T> Row<T> ptr(int r) const
    {
        return {lo.ptr<T>(r),hi.ptr<T>(r-first)};
    }
};
