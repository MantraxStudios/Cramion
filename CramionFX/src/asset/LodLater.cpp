// Los niveles de detalle que se hacen en segundo plano (LodCache.h, setLodsInBackground).
#include "CramionFX/asset/LodCache.h"
#include "LodStore.h"

#include <CramionFX/core/Parallel.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <exception>
#include <iostream>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace cramion::asset {
namespace {

std::atomic<bool> g_background{false};
std::atomic<std::int64_t> g_allowed{0};  // us de CPU que se hacen al momento...
std::atomic<std::int64_t> g_left{0};     // ... y los que quedan de esos
std::atomic<std::uint32_t> g_later{0};
thread_local bool t_now = false;

void lowerPriority() {
#if defined(_WIN32)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
}

// Las mallas que esperan siguen en memoria aunque el juego suelte las suyas: con esto
// en la cola, las demas se quedan para la proxima vez que se abra el proyecto.
constexpr std::size_t kMostBytes = std::size_t{1} << 30;

class LodQueue {
public:
    LodQueue() { lodCacheActive(); }  // (las carpetas, antes: se destruyen despues)
    ~LodQueue() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
            waiting_.clear();
            cancel_ = true;
        }
        wake_.notify_all();
        for (std::thread& thread : threads_) thread.join();
    }

    void add(const ModelData& model, std::vector<std::uint8_t> cutouts, std::uint64_t geometry, std::uint64_t key) {
        auto work = std::make_unique<Work>();
        // Solo lo que decide los niveles: la malla la comparte con el modelo.
        work->model.name = model.name;
        work->model.vertices = model.vertices;
        work->model.indices = model.indices;
        work->model.submeshes = model.submeshes;
        work->model.vertex_colors = model.vertex_colors;
        work->model.materials = model.materials;
        work->model.bones = model.bones;
        work->model.lightmap_uvs = model.lightmap_uvs;
        work->cutouts = std::move(cutouts);
        work->geometry = geometry;
        work->key = key;
        work->bytes = model.vertices.size() * (sizeof(SkinnedVertex) + sizeof(std::uint32_t)) +
                      model.indices.size() * sizeof(std::uint32_t) + model.lightmap_uvs.size() * sizeof(core::Vec2);
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (stop_ || (bytes_ > 0 && bytes_ + work->bytes > kMostBytes)) return;
            if (!keys_.insert(key).second) return;  // (la misma malla en otro modelo)
            bytes_ += work->bytes;
            if (waiting_.empty() && running_ == 0) {
                done_ = 0;
                start_ = std::chrono::steady_clock::now();
            }
            waiting_.push_back(std::move(work));
            if (threads_.empty()) {
                const unsigned count = std::clamp(std::thread::hardware_concurrency() / 4u, 1u, 4u);
                for (unsigned i = 0; i < count; ++i) threads_.emplace_back([this] { run(); });
            }
        }
        wake_.notify_one();
    }

    // Tira lo que quede y espera a que nadie este con uno a medias.
    void clear() {
        std::unique_lock<std::mutex> lock(mutex_);
        for (const std::unique_ptr<Work>& work : waiting_) bytes_ -= work->bytes;
        waiting_.clear();
        keys_.clear();
        cancel_ = true;
        idle_.wait(lock, [&] { return running_ == 0; });
        cancel_ = false;
    }

    std::size_t size() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return waiting_.size() + running_;
    }

private:
    struct Work {
        ModelData model;
        std::vector<std::uint8_t> cutouts;
        std::uint64_t geometry = 0;
        std::uint64_t key = 0;
        std::size_t bytes = 0;
    };

    void run() {
        lowerPriority();
        const core::SerialScope serial;  // los hilos del motor son del juego
        for (;;) {
            std::unique_ptr<Work> work;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                wake_.wait(lock, [&] { return stop_ || !waiting_.empty(); });
                if (stop_) return;
                work = std::move(waiting_.front());
                waiting_.pop_front();
                ++running_;
            }
            try {
                buildAndStoreLods(work->model, work->cutouts, work->geometry, work->key, cancel_);
            } catch (const std::exception& e) {
                std::cerr << "[Modelo] " << work->model.name << ": no se pudieron hacer sus niveles de detalle: " << e.what() << "\n";
            }
            const std::uint64_t key = work->key;
            const std::size_t bytes = work->bytes;
            work.reset();
            const std::lock_guard<std::mutex> lock(mutex_);
            --running_;
            bytes_ -= bytes;
            keys_.erase(key);
            if (!cancel_ && ++done_ > 0 && waiting_.empty() && running_ == 0) {
                std::cout << "[Modelo] Niveles de detalle: " << done_ << " modelos hechos en segundo plano en "
                          << std::chrono::duration<float>(std::chrono::steady_clock::now() - start_).count()
                          << " s (se usan la proxima vez que se lean)" << std::endl;
            }
            if (running_ == 0) idle_.notify_all();
        }
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    std::condition_variable idle_;
    std::deque<std::unique_ptr<Work>> waiting_;
    std::unordered_set<std::uint64_t> keys_;  // las que esperan o se estan haciendo
    std::vector<std::thread> threads_;
    std::size_t running_ = 0;
    std::size_t bytes_ = 0;  // de las mallas que esperan o se estan haciendo
    std::size_t done_ = 0;
    std::chrono::steady_clock::time_point start_{};
    std::atomic<bool> cancel_{false};
    bool stop_ = false;
};

std::atomic<bool> g_queue_used{false};
LodQueue& queue() {
    static LodQueue q;
    g_queue_used = true;
    return q;
}

}  // namespace

void setLodsInBackground(bool on, float seconds) {
    g_allowed = static_cast<std::int64_t>(std::max(seconds, 0.0f) * 1e6f);
    g_left = g_allowed.load();
    g_background = on;
}

BuildLodsNow::BuildLodsNow() : before_(t_now) { t_now = true; }
BuildLodsNow::~BuildLodsNow() { t_now = before_; }

std::size_t lodsWaiting() { return g_queue_used ? queue().size() : 0; }

bool lodsCanWait(float seconds) {
    if (!g_background || t_now) return false;
    const auto cost = static_cast<std::int64_t>(std::max(seconds, 0.0f) * 1e6f);
    if (g_left.fetch_sub(cost) >= cost) return false;
    g_left += cost;
    return true;
}

void buildLodsLater(const ModelData& model, std::vector<std::uint8_t> cutouts, std::uint64_t geometry, std::uint64_t key) {
    ++g_later;
    queue().add(model, std::move(cutouts), geometry, key);
}

std::uint32_t lodsLeftForLater() { return g_later.load(); }

void restartLodQueue() {
    g_left = g_allowed.load();
    if (g_queue_used) queue().clear();
}

}  // namespace cramion::asset
