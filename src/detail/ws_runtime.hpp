#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <exception>
#include <functional>
#include <latch>
#include <libwebsockets.h>
#include <memory>
#include <mutex>
#include <new>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <pthread.h>
#endif

#if defined(__linux__) && defined(__GLIBC__) && defined(_GNU_SOURCE)
#define POLYMARKET_USE_PTHREAD_TRYJOIN 1
#define POLYMARKET_USE_PTHREAD_EXIT_KEY 0
#elif !defined(_WIN32)
#define POLYMARKET_USE_PTHREAD_TRYJOIN 0
#define POLYMARKET_USE_PTHREAD_EXIT_KEY 1
#else
#define POLYMARKET_USE_PTHREAD_TRYJOIN 0
#define POLYMARKET_USE_PTHREAD_EXIT_KEY 0
#endif

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace polymarket::detail {

// LWS 4.4+ can permanently clean up OpenSSL after its final TLS context.
// One idle context keeps other HTTP/crypto clients usable across reconnects.
inline bool keep_tls_initialized() {
	static lws_context* const keeper = [] {
		static const std::array<lws_protocols, 2> protocols{
			{{"polymarket-keeper", lws_callback_http_dummy, 0, 0, 0, nullptr, 0},
			 {nullptr, nullptr, 0, 0, 0, nullptr, 0}}};
		lws_context_creation_info info{};
		info.port = CONTEXT_PORT_NO_LISTEN;
		info.protocols = protocols.data();
		info.options = LWS_SERVER_OPTION_DO_SSL_GLOBAL_INIT;
		return lws_create_context(&info);
	}();
	return keeper != nullptr;
}

// Move-only worker handle with a strictly non-blocking try_reap() that
// reclaims exited workers without blocking the caller or spawning a background thread.
class WorkerThread {
public:
	WorkerThread() noexcept = default;

	explicit WorkerThread(std::function<void()> task) {
#if POLYMARKET_USE_PTHREAD_TRYJOIN
		std::unique_ptr<StartData> data = std::make_unique<StartData>(StartData{std::move(task)});
		const int rc = pthread_create(&handle_, nullptr, &WorkerThread::start_routine, data.get());
		if (rc != 0) {
			throw std::system_error(rc, std::generic_category(), "pthread_create failed");
		}
		const StartData* const transferred = data.release();
		(void)transferred;
		joinable_ = true;
#elif POLYMARKET_USE_PTHREAD_EXIT_KEY
		exited_ = std::make_shared<std::atomic<bool>>(false);
		std::unique_ptr<StartData> data =
			std::make_unique<StartData>(StartData{std::move(task), exited_});
		const int rc = pthread_create(&handle_, nullptr, &WorkerThread::start_routine, data.get());
		if (rc != 0) {
			exited_.reset();
			throw std::system_error(rc, std::generic_category(), "pthread_create failed");
		}
		const StartData* const transferred = data.release();
		(void)transferred;
		joinable_ = true;
#else
		thread_ = std::thread(std::move(task));
#endif
	}

	WorkerThread(const WorkerThread&) = delete;
	WorkerThread& operator=(const WorkerThread&) = delete;

	WorkerThread(WorkerThread&& other) noexcept { move_from(std::move(other)); }

	WorkerThread& operator=(WorkerThread&& other) noexcept {
		if (this != &other) {
			if (joinable()) {
				std::terminate();
			}
			move_from(std::move(other));
		}
		return *this;
	}

	~WorkerThread() {
		if (joinable()) {
			std::terminate();
		}
	}

	[[nodiscard]] bool joinable() const noexcept {
#if POLYMARKET_USE_PTHREAD_TRYJOIN || POLYMARKET_USE_PTHREAD_EXIT_KEY
		return joinable_;
#else
		return thread_.joinable();
#endif
	}

	[[nodiscard]] bool is_current_thread() const noexcept {
#if POLYMARKET_USE_PTHREAD_TRYJOIN || POLYMARKET_USE_PTHREAD_EXIT_KEY
		return joinable_ && pthread_equal(handle_, pthread_self()) != 0;
#else
		return thread_.joinable() && thread_.get_id() == std::this_thread::get_id();
#endif
	}

	[[nodiscard]] bool try_reap() noexcept {
		if (!joinable()) {
			return true;
		}
		if (is_current_thread()) {
			return false;
		}
#if POLYMARKET_USE_PTHREAD_TRYJOIN
		const int rc = pthread_tryjoin_np(handle_, nullptr);
		if (rc == 0) {
			joinable_ = false;
			handle_ = pthread_t{};
			return true;
		}
		return false;
#elif POLYMARKET_USE_PTHREAD_EXIT_KEY
		if (exited_ && exited_->load(std::memory_order_acquire)) {
			detach();
			return !joinable_;
		}
		return false;
#elif defined(_WIN32)
		const DWORD wait_rc = WaitForSingleObject(static_cast<HANDLE>(thread_.native_handle()), 0);
		if (wait_rc != WAIT_OBJECT_0) {
			return false;
		}
		try {
			thread_.join();
			return true;
		} catch (...) { // NOLINT(bugprone-empty-catch): treat failed join as not yet reaped
			return false;
		}
#else
		return false;
#endif
	}

	void join() {
		if (!joinable()) {
			throw std::system_error(std::make_error_code(std::errc::invalid_argument));
		}
		if (is_current_thread()) {
			throw std::system_error(std::make_error_code(std::errc::resource_deadlock_would_occur));
		}
#if POLYMARKET_USE_PTHREAD_TRYJOIN || POLYMARKET_USE_PTHREAD_EXIT_KEY
		const int rc = pthread_join(handle_, nullptr);
		if (rc != 0) {
			throw std::system_error(rc, std::generic_category(), "pthread_join failed");
		}
		joinable_ = false;
		handle_ = pthread_t{};
#if POLYMARKET_USE_PTHREAD_EXIT_KEY
		exited_.reset();
#endif
#else
		thread_.join();
#endif
	}

	void detach() noexcept {
		if (!joinable()) {
			return;
		}
#if POLYMARKET_USE_PTHREAD_TRYJOIN || POLYMARKET_USE_PTHREAD_EXIT_KEY
		if (pthread_detach(handle_) == 0) {
			joinable_ = false;
			handle_ = pthread_t{};
#if POLYMARKET_USE_PTHREAD_EXIT_KEY
			exited_.reset();
#endif
		}
#else
		try {
			thread_.detach();
		} catch (...) { // NOLINT(bugprone-empty-catch): best-effort detach
		}
#endif
	}

private:
#if POLYMARKET_USE_PTHREAD_TRYJOIN
	struct StartData {
		std::function<void()> fn;
	};

	static void* start_routine(void* arg) noexcept {
		const std::unique_ptr<StartData> data(static_cast<StartData*>(arg));
		try {
			data->fn();
		} catch (...) {
			std::terminate();
		}
		return nullptr;
	}

	void move_from(WorkerThread&& other) noexcept {
		handle_ = other.handle_;
		joinable_ = other.joinable_;
		other.handle_ = pthread_t{};
		other.joinable_ = false;
	}

	pthread_t handle_{};
	bool joinable_{false};
#elif POLYMARKET_USE_PTHREAD_EXIT_KEY
	struct StartData {
		std::function<void()> fn;
		std::shared_ptr<std::atomic<bool>> exited;
	};

	struct ExitKey {
		pthread_key_t key{};
		bool valid{false};
	};

	static ExitKey exit_key() noexcept {
		static const ExitKey created = []() noexcept {
			ExitKey result{};
			result.valid = pthread_key_create(&result.key, &WorkerThread::on_thread_exit) == 0;
			return result;
		}();
		return created;
	}

	static void on_thread_exit(void* arg) noexcept {
		const std::unique_ptr<std::shared_ptr<std::atomic<bool>>> slot(
			static_cast<std::shared_ptr<std::atomic<bool>>*>(arg));
		if (slot && *slot) {
			(*slot)->store(true, std::memory_order_release);
		}
	}

	static void* start_routine(void* arg) noexcept {
		std::unique_ptr<StartData> data(static_cast<StartData*>(arg));
		std::shared_ptr<std::atomic<bool>> exited = std::move(data->exited);
		bool key_registered = false;
		const ExitKey key = exit_key();
		if (key.valid && exited) {
			std::unique_ptr<std::shared_ptr<std::atomic<bool>>> slot(
				new (std::nothrow) std::shared_ptr<std::atomic<bool>>(exited));
			if (slot && pthread_setspecific(key.key, slot.get()) == 0) {
				const std::shared_ptr<std::atomic<bool>>* const transferred = slot.release();
				(void)transferred;
				key_registered = true;
			}
		}
		std::function<void()> fn = std::move(data->fn);
		data.reset();
		try {
			fn();
		} catch (...) {
			std::terminate();
		}
		if (!key_registered && exited) {
			exited->store(true, std::memory_order_release);
		}
		return nullptr;
	}

	void move_from(WorkerThread&& other) noexcept {
		handle_ = other.handle_;
		joinable_ = other.joinable_;
		exited_ = std::move(other.exited_);
		other.handle_ = pthread_t{};
		other.joinable_ = false;
	}

	pthread_t handle_{};
	bool joinable_{false};
	std::shared_ptr<std::atomic<bool>> exited_;
#else
	void move_from(WorkerThread&& other) noexcept { thread_ = std::move(other.thread_); }

	std::thread thread_;
#endif
};

class RetiredThreads {
public:
	static std::shared_ptr<RetiredThreads> shared() {
		struct State {
			std::mutex mutex;
			std::shared_ptr<RetiredThreads> pool;
			bool exiting{false};
		};
		static State* const state = []() {
			State* const created = new State{};
			created->pool = std::make_shared<RetiredThreads>();
			static struct ExitGuard {
				State* target;
				~ExitGuard() noexcept {
					std::shared_ptr<RetiredThreads> pool;
					{
						const std::lock_guard lock(target->mutex);
						target->exiting = true;
						pool = std::move(target->pool);
					}
					try {
						if (pool) {
							(void)pool->reap(true);
						}
					} catch (...) { // NOLINT(bugprone-empty-catch): process exit cleanup
					}
				}
			} exit_guard{created};
			(void)exit_guard;
			return created;
		}();
		const std::lock_guard lock(state->mutex);
		return state->exiting ? std::shared_ptr<RetiredThreads>{} : state->pool;
	}

	RetiredThreads() = default;
	RetiredThreads(const RetiredThreads&) = delete;
	RetiredThreads& operator=(const RetiredThreads&) = delete;

	~RetiredThreads() noexcept {
		try {
			(void)reap(true);
		} catch (...) { // NOLINT(bugprone-empty-catch): process exit cannot propagate exceptions
		}
	}

	// Never block joining on the calling thread or spawn a background reaper.
	void adopt(WorkerThread thread) noexcept {
		const bool incoming_reaped = !thread.joinable() || thread.try_reap();
		try {
			const std::lock_guard lock(mutex_);
			if (exiting_) {
				if (!incoming_reaped) {
					thread.detach();
				}
				return;
			}
			sweep_locked();
			if (!incoming_reaped) {
				threads_.push_back(std::move(thread));
			}
		} catch (...) { // NOLINT(bugprone-empty-catch): detach rather than terminate on OOM
			if (thread.joinable()) {
				thread.detach();
			}
		}
	}

	bool reap(bool all = false) {
		bool joined_any = false;
		for (;;) {
			std::vector<WorkerThread> batch;
			{
				const std::lock_guard lock(mutex_);
				if (all) {
					if (threads_.empty()) {
						exiting_ = true;
						return joined_any;
					}
					batch.swap(threads_);
				} else {
					return sweep_locked();
				}
			}
			for (WorkerThread& worker : batch) {
				if (!worker.joinable()) {
					continue;
				}
				if (worker.is_current_thread()) {
					worker.detach();
				} else {
					try {
						worker.join();
						joined_any = true;
					} catch (...) { // NOLINT(bugprone-empty-catch): continue reaping workers
						worker.detach();
					}
				}
			}
		}
	}

private:
	bool sweep_locked() {
		bool joined_any = false;
		std::size_t kept = 0;
		for (std::size_t i = 0; i < threads_.size(); ++i) {
			if (threads_[i].try_reap()) {
				joined_any = true;
			} else {
				if (kept != i) {
					threads_[kept] = std::move(threads_[i]);
				}
				++kept;
			}
		}
		threads_.resize(kept);
		return joined_any;
	}

	std::mutex mutex_;
	std::vector<WorkerThread> threads_;
	bool exiting_{false};
};

struct WsRuntime {
	lws_context* context{nullptr};
	lws* wsi{nullptr}; // service thread after start()
	std::atomic<bool> connected{false};
	std::atomic<bool> should_stop{true};
	std::atomic<bool> worker_running{false};

	void wake() {
		const std::lock_guard lock(context_mutex_);
		if (context)
			lws_cancel_service(context);
	}
	void release_context() {
		lws_sul_cancel(&timer_.sul);
		lws_context* previous = nullptr;
		{
			const std::lock_guard lock(context_mutex_);
			previous = std::exchange(context, nullptr);
			wsi = nullptr;
		}
		if (previous)
			lws_context_destroy(previous);
		timer_.sul = {};
	}
	[[nodiscard]] bool can_connect() const { return !on_service_thread_ && !retired_; }

	template <class... Slots>
	void retire(Slots&... slots) noexcept {
		retired_ = true;
		should_stop.store(true, std::memory_order_release);
		connected.store(false, std::memory_order_release);
		(slots.close(), ...);
		try {
			stop();
		} catch (...) { // NOLINT(bugprone-empty-catch): teardown cannot propagate exceptions
		}
	}

	void stop() {
		should_stop.store(true, std::memory_order_release);
		connected.store(false, std::memory_order_release);
		wake();
		// Leave an ordinary callback disconnect joinable by the next caller.
		if (on_service_thread_ && !retired_)
			return;
		WorkerThread previous;
		std::shared_ptr<RetiredThreads> pool;
		{
			const std::lock_guard lock(thread_mutex_);
			previous = std::move(thread_);
			pool = retired_threads_;
		}
		if (previous.joinable()) {
			if (on_service_thread_) {
				if (pool) {
					pool->adopt(std::move(previous));
				} else {
					previous.detach();
				}
			} else {
				previous.join();
			}
		}
	}
	template <class State, class Tick>
	void start(const std::shared_ptr<State>& state, Tick tick) {
		// Initialize the pool after OpenSSL so its exit handler joins workers first.
		(void)keep_tls_initialized();
		const std::shared_ptr<RetiredThreads> pool = RetiredThreads::shared();
		if (pool) {
			(void)pool->reap(false);
		}
		const std::shared_ptr<std::latch> ready = std::make_shared<std::latch>(1);
		lws_context* const active = context;
		timer_.owner = this;
		lws_sul_schedule(active, 0, &timer_.sul, &timer_callback, 100000);
		worker_running.store(true, std::memory_order_release);
		try {
			const std::lock_guard lock(thread_mutex_);
			retired_threads_ = pool;
			thread_ = WorkerThread([worker_state = state, ready, active, tick]() mutable {
				on_service_thread_ = true;
				ready->wait();
				try {
					while (!worker_state->should_stop.load(std::memory_order_acquire)) {
						if (lws_service(active, 0) < 0)
							break;
						if (!worker_state->should_stop.load(std::memory_order_acquire))
							tick(*worker_state);
					}
				} catch (...) {
					// Transport failures end this connection.
					worker_state->connected.store(false, std::memory_order_release);
				}
				worker_state->connected.store(false, std::memory_order_release);
				worker_state->release_context();
				worker_state->worker_running.store(false, std::memory_order_release);
				worker_state.reset();
			});
		} catch (...) {
			worker_running.store(false, std::memory_order_release);
			release_context();
			throw;
		}
		ready->count_down();
	}

private:
	struct Timer {
		lws_sorted_usec_list_t sul{};
		WsRuntime* owner{nullptr};
	} timer_;
	static void timer_callback(lws_sorted_usec_list_t* sul) {
		Timer* timer = reinterpret_cast<Timer*>(sul);
		WsRuntime& owner = *timer->owner;
		if (owner.should_stop.load(std::memory_order_acquire))
			return;
		owner.wake();
		lws_sul_schedule(owner.context, 0, sul, &timer_callback, 100000);
	}
	inline static thread_local bool on_service_thread_{false};
	std::atomic<bool> retired_{false};
	std::mutex context_mutex_;
	std::mutex thread_mutex_;
	WorkerThread thread_;
	std::shared_ptr<RetiredThreads> retired_threads_;
};
} // namespace polymarket::detail
