// SPDX-License-Identifier: GPL-3.0-or-later
// Based on OpenCV's FLANN KDTreeIndex, BSD notice in swift/Licenses/FLANN.txt.
#include "TriangleIndex.hpp"
#include <future>
#include <memory>
#include <thread>
// Private to the MoonLabeler FLANN translation unit. This is only used by
// the crater descriptor search, which always requests four 5-D L2 trees.
namespace cvflann {
class CompactFive final : public KDTreeIndex<L2<float>> {
    using Base = KDTreeIndex<L2<float>>;
    using Branch = BranchStruct<int*,float>;
    std::unique_ptr<int[]> words[4];
    Heap<Branch> heap;
    DynamicBitset visited;

    // Same sample, mean, variance and tie rules as FLANN's meanSplit.
    // Use fixed-size, private accumulators for five-coordinate descriptors.
    int partition(int *indices,int n,int &axis,float &split) {
        float mean[5]{},variance[5]{};
        const int count=std::min(int(SAMPLE_MEAN)+1,n);
        for(int i=0;i<count;++i) Sum(dataset_[indices[i]],5,mean);
        for(float &value:mean)value/=count;
        for(int i=0;i<count;++i) Var(dataset_[indices[i]],mean,5,variance);
        axis=selectDivision(variance);
        split=mean[axis];
        int a,b;
        planeSplit(indices,n,axis,split,a,b);
        return (a==n || b==0) ? n/2 : a>n/2 ? a : b<n/2 ? b : n/2;
    }
    struct Job { int *node,*indices,n; cv::RNG start; };
    // A subtree with n leaves has n-1 splits and occupies 3*n-2 words.
    // A negative tag is a leaf. Otherwise store the left count and axis,
    // followed by the split's exact float bits.
    void build(int *node,int *indices,int n,std::vector<Job> *jobs=nullptr) {
        if(n==1) { *node=-1-indices[0]; return; }
        if(jobs && n<=16384) {
            // Every subtree on n leaves consumes n-1 RNG draws in preorder.
            // Save the starting state and skip its exact span in the caller.
            auto &rng=cv::theRNG();
            jobs->push_back({node,indices,n,rng});
            for(int i=1;i<n;++i)rng.next();
            return;
        }
        int axis;
        float split;
        const int left=partition(indices,n,axis,split);
        node[0]=(left<<3)|axis;
        std::memcpy(node+1,&split,sizeof(split));
        build(node+2,indices,left,jobs);
        build(node+3*left,indices+left,n-left,jobs);
    }
    void finish(const std::vector<Job> &jobs,const std::atomic_bool *cancelled) {
        // OpenCV can serialize parallel_for_ when SIFT is running beside
        // the crater search. Leave most cores for the image pipeline.
        std::atomic_size_t cursor{0};
        auto run=[&] {
            auto &rng=cv::theRNG();
            struct Restore {cv::RNG &rng,before; ~Restore(){rng=before;} } restore{rng,rng};
            for(;;) {
                const auto i=cursor.fetch_add(1,std::memory_order_relaxed);
                if(i>=jobs.size() || (cancelled && cancelled->load(std::memory_order_relaxed)))return;
                const auto &job=jobs[i];
                rng=job.start;
                build(job.node,job.indices,job.n);
            }
        };
        const auto threads=std::min(4u,std::thread::hardware_concurrency()/3);
        std::future<void> workers[3];
        for(unsigned t=1;t<threads;++t) {
            try { workers[t-1]=std::async(std::launch::async,run); }
            catch(const std::system_error &) { break; }
        }
        run();
        for(auto &worker:workers)if(worker.valid())worker.get();
    }
public:
    explicit CompactFive(const cv::Mat &input, const std::atomic_bool *cancelled)
        : Base(Matrix<float>(const_cast<float *>(input.ptr<float>()),input.rows,5)),
          heap(std::min(4096,input.rows)),visited(input.rows) {
        static_assert(sizeof(int)==sizeof(float),"Packed FLANN expects 32-bit words");
        CV_Assert(input.cols==5 && input.type()==CV_32FC1 && input.isContinuous() &&
                  input.rows>0 && input.rows<=INT_MAX/8);
        for(auto &tree:words) {
            if(cancelled && cancelled->load(std::memory_order_relaxed))return;
            cv::randShuffle(vind_);
            tree.reset(new int[3*size_-2]);
            std::vector<Job> jobs;
            build(tree.get(),vind_.data(),int(size_),size_>=65536 ? &jobs : nullptr);
            if(!jobs.empty())finish(jobs,cancelled);
        }
    }
    void findNeighbors(ResultSet<float>& result,const float *query,const SearchParams &params) override {
        const int limit=get_param(params,"checks",32);
        CV_Assert(limit>0);
        int visits=0;
        visited.clear();
        heap.clear();
        auto descend=[&](int *node,float minimum){
            if(result.worstDist()<minimum)return;
            while(node[0]>=0) {
                const int axis=node[0]&7;
                float split;
                std::memcpy(&split,node+1,sizeof(split));
                int *next=node+2,*other=node+3*(node[0]>>3);
                if(!(query[axis]-split<0))std::swap(next,other);
                const float bound=minimum+distance_.accum_dist(query[axis],split,axis);
                if(bound<result.worstDist() || !result.full()) {
                    // Heap::insert silently drops a branch when full. A small
                    // custom catalogue can have more pending branches than
                    // rows across four trees. Grow only as the query needs it.
                    if(heap.size()==heap.capacity())heap.reserve(2*heap.capacity());
                    heap.insert(Branch(other,bound));
                }
                node=next;
            }
            const int index=-1-node[0];
            if(visited.test(index) || (visits>=limit && result.full()))return;
            visited.set(index);
            ++visits;
            result.addPoint(distance_(dataset_[index],query,5),index);
        };
        for(auto &tree:words) {
            descend(tree.get(),0);
            if(visits>=limit && result.full())break;
        }
        Branch branch;
        while(heap.popMin(branch) && (visits<limit || !result.full()))descend(branch.node,branch.mindist);
        CV_Assert(result.full());
    }
};
}

// The input matrix is borrowed only for this call. Keep the normal
// OpenCV interface and its persistent, copy-owning index unmodified.
namespace mn { namespace features {
void triangleNeighbours(const cv::Mat &train, const cv::Mat &query, int k, int checks,
                        cv::Mat &indices, cv::Mat &distances, const std::atomic_bool *cancelled)
{
    if(cancelled && cancelled->load(std::memory_order_relaxed))return;
    CV_Assert(query.type()==CV_32FC1 && query.cols==5 && query.isContinuous() &&
              k>0 && k<=train.rows && checks>=k);
    cvflann::CompactFive index(train,cancelled);
    if(cancelled && cancelled->load(std::memory_order_relaxed))return;
    indices.create(query.rows,k,CV_32S);
    distances.create(query.rows,k,CV_32F);
    cvflann::Matrix<float> q(const_cast<float *>(query.ptr<float>()),query.rows,5);
    cvflann::Matrix<float> d(distances.ptr<float>(),query.rows,k);
    cvflann::Matrix<int> i(indices.ptr<int>(),query.rows,k);
    index.knnSearch(q,i,d,k,cvflann::SearchParams(checks));
}
}}
