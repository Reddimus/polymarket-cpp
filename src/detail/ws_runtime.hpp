#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <latch>
#include <libwebsockets.h>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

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

// Joining between callbacks can deadlock. Reap their workers before process exit.
struct ThreadExitSignal {
	std::shared_ptr<std::atomic<bool>> finished;
	~ThreadExitSignal() noexcept {
		if (finished)
			finished->store(true, std::memory_order_release);
	}
};

class RetiredThreads {
public:
	using Finished = std::shared_ptr<std::atomic<bool>>;

	static RetiredThreads& instance() {
		static RetiredThreads value;
		return value;
	}
	~RetiredThreads() noexcept {
		try {
			// A retiring worker may destroy another client during the join.
			while (reap(true)) {
			}
		} catch (...) {
			// Best-effort process-exit cleanup; cannot propagate from destructor.
			threads_.clear();
		}
	}
	void adopt(std::thread thread, Finished finished) noexcept {
		try {
			(void)reap(false);
		} catch (...) { // NOLINT(bugprone-empty-catch): adopt must stay noexcept.
						// Keep adopting even if reaping an earlier worker threw.
		}
		try {
			const std::lock_guard lock(mutex_);
			threads_.reserve(threads_.size() + 1);
			threads_.push_back({std::move(thread), std::move(finished)});
		} catch (...) {
			if (thread.joinable())
				thread.detach();
		}
	}
	bool reap(bool all = false) {
		std::vector<Record> ready;
		{
			const std::lock_guard lock(mutex_);
			if (all)
				ready.swap(threads_);
			else {
				ready.reserve(threads_.size());
				std::size_t kept = 0;
				for (std::size_t i = 0; i < threads_.size(); ++i) {
					if ((!threads_[i].finished ||
						 threads_[i].finished->load(std::memory_order_acquire)) &&
						threads_[i].thread.get_id() != std::this_thread::get_id())
						ready.push_back(std::move(threads_[i]));
					else {
						if (kept != i)
							threads_[kept] = std::move(threads_[i]);
						++kept;
					}
				}
				threads_.resize(kept);
			}
		}
		for (Record& record : ready)
			if (record.thread.joinable()) {
				if (record.thread.get_id() == std::this_thread::get_id())
					record.thread.detach();
				else
					record.thread.join();
			}
		return !ready.empty();
	}

private:
	std::mutex mutex_;
	struct Record {
		std::thread thread;
		Finished finished;
	};
	std::vector<Record> threads_;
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
	void retire(Slots&... slots) {
		retired_ = true;
		should_stop.store(true, std::memory_order_release);
		connected.store(false, std::memory_order_release);
		(slots.close(), ...);
		stop();
	}

	void stop() {
		should_stop.store(true, std::memory_order_release);
		connected.store(false, std::memory_order_release);
		wake();
		// Leave an ordinary callback disconnect joinable by the next caller.
		if (on_service_thread_ && !retired_)
			return;
		std::thread previous;
		{
			const std::lock_guard lock(thread_mutex_);
			previous = std::move(thread_);
		}
		if (previous.joinable()) {
			if (on_service_thread_)
				RetiredThreads::instance().adopt(std::move(previous), finished_);
			else
				previous.join();
		}
	}
	template <class State, class Tick>
	void start(const std::shared_ptr<State>& state, Tick tick) {
		// Initialize the reaper after OpenSSL so its exit handler joins workers first.
		(void)RetiredThreads::instance();
		const std::shared_ptr<std::latch> ready = std::make_shared<std::latch>(1);
		const RetiredThreads::Finished finished = std::make_shared<std::atomic<bool>>(false);
		finished_ = finished;
		lws_context* const active = context;
		timer_.owner = this;
		lws_sul_schedule(active, 0, &timer_.sul, &timer_callback, 100000);
		worker_running.store(true, std::memory_order_release);
		try {
			const std::lock_guard lock(thread_mutex_);
			thread_ = std::thread(
				[worker_state = state, ready, active, tick, thread_exit = finished]() mutable {
					on_service_thread_ = true;
					thread_local ThreadExitSignal exit_signal;
					exit_signal.finished = std::move(thread_exit);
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
	std::thread thread_;
	RetiredThreads::Finished finished_;
};
} // namespace polymarket::detail
