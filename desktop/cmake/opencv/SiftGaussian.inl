// SPDX-License-Identifier: GPL-3.0-or-later
// Insert in namespace cv before createInitialImage in sift.dispatch.cpp.
// Across columns the sums are independent. Within a column, match OpenCV's
// RowFilter then SymmColumnFilter exactly, including the float roundings.
template<int R>
static inline void moonGaussRow(const float *__restrict src, float *__restrict dst,
                                int width, const float *__restrict k)
{
#ifdef __clang__
#pragma clang loop vectorize_width(4) interleave_count(2)
#endif
    for (int x = 0; x < width; ++x) {
        float sum = k[0]*src[x];
#ifdef __clang__
#pragma clang loop unroll(full)
#endif
        for (int i = 1; i <= 2*R; ++i)
            sum += k[i]*src[x+i];
        dst[x] = sum;
    }
}

template<int R, int Pitch>
static inline void moonGaussColumn(const float *__restrict center, float *__restrict dst,
                                   int width, const float *__restrict k)
{
#ifdef __clang__
#pragma clang loop vectorize_width(4) interleave_count(2)
#endif
    for (int x = 0; x < width; ++x) {
        float sum = k[R]*center[x] + 0.f;
#ifdef __clang__
#pragma clang loop unroll(full)
#endif
        for (int i = 1; i <= R; ++i)
            sum += k[R+i]*(center[x+i*Pitch] + center[x-i*Pitch]);
        dst[x] = sum;
    }
}

template<int R>
static void moonGaussTiles(const Mat &src, Mat &dst, const float *k, int first = 0)
{
    if (!first) dst.create(src.size(), src.type());
    // std::min binds by reference. Give the tile stride static storage so
    // MSVC never captures it in the lambda used for the array and template.
    static constexpr int pitch = 256;
    const int nx = (src.cols+pitch-1)/pitch;
    const int th = std::min(256, std::max(32, dst.rows*nx / (2*std::max(1,getNumThreads()))));
    const int ny = (dst.rows+th-1)/th;
    auto run = [&](const Range &range) {
        AutoBuffer<float> scratch((th+2*R)*pitch);
        float border[pitch+2*R];
        for (int tile = range.start; tile < range.end; ++tile) {
            const int x = (tile%nx)*pitch, y = (tile/nx)*th;
            const int width = std::min(pitch,src.cols-x), height = std::min(th,dst.rows-y);
            const int left = std::max(0,R-x), right = std::max(0,x+width+R-src.cols);
            const int inside = width+2*R-left-right;
            for (int i = 0; i < height+2*R; ++i) {
                // BORDER_REFLECT_101. Smaller images use GaussianBlur.
                const int yy = first+y+i-R;
                const auto *line = src.ptr<float>(yy<0 ? -yy : yy>=src.rows ? 2*src.rows-2-yy : yy);
                const float *in = line + (x-R+left);
                if (left || right) {
                    for (int j=0; j<left; ++j) border[j] = line[left-j];
                    std::memcpy(border+left,in,inside*sizeof(float));
                    for (int j=0; j<right; ++j) border[left+inside+j] = line[src.cols-2-j];
                    in = border;
                }
                moonGaussRow<R>(in,scratch.data()+i*pitch,width,k);
                if (i >= 2*R)
                    moonGaussColumn<R,pitch>(scratch.data()+(i-R)*pitch,dst.ptr<float>(y+i-2*R)+x,width,k);
            }
        }
    };
    if (src.total()<32768) run(Range(0,nx*ny));
    else parallel_for_(Range(0,nx*ny),run);
}

static void moonSiftGaussian(const Mat &src, Mat &dst, double sigma)
{
    // The stock 1.6-sigma, 3-layer SIFT uses these five kernel lengths.
    const int size = cvRound(sigma*4*2+1)|1;
    if (src.type()==CV_32FC1 && !src.isSubmatrix() && src.data!=dst.data &&
        src.cols>size/2 && src.rows>size/2 &&
        (size==11 || size==13 || size==17 || size==21 || size==27)) {
        const Mat taps = getGaussianKernel(size,sigma,CV_32F);
        const float *k = taps.ptr<float>();
        switch (size) {
        case 11: return moonGaussTiles<5>(src,dst,k);
        case 13: return moonGaussTiles<6>(src,dst,k);
        case 17: return moonGaussTiles<8>(src,dst,k);
        case 21: return moonGaussTiles<10>(src,dst,k);
        case 27: return moonGaussTiles<13>(src,dst,k);
        }
    }
    GaussianBlur(src,dst,Size(),sigma,sigma);
}
