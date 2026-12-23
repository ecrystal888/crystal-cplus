#pragma once

#include "crystal/ide/task.hpp"

#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>
#include <utility>

namespace crystal::ide::detail {

template <typename Result>
struct AsyncOutcome {
    Result result;
    bool cancelled{false};
    bool succeeded{true};
};

template <typename Result>
class AsyncOperation final {
public:
    using Runner = std::function<AsyncOutcome<Result>(std::stop_token)>;

    explicit AsyncOperation(Runner runner) : runner_(std::move(runner)) {}
    AsyncOperation(const AsyncOperation&) = delete;
    AsyncOperation& operator=(const AsyncOperation&) = delete;
    ~AsyncOperation() {
        cancel();
    }

    bool start() {
        if (!claim()) {
            return false;
        }
        worker_ = std::jthread([this]() {
            execute(stop_source_.get_token());
        });
        return true;
    }

    bool execute_inline() {
        if (!claim()) {
            return false;
        }
        execute(stop_source_.get_token());
        return true;
    }

    void cancel() {
        stop_source_.request_stop();
        bool notify = false;
        {
            const std::lock_guard lock(mutex_);
            if (status_ == TaskStatus::pending) {
                result_.emplace();
                status_ = TaskStatus::cancelled;
                notify = true;
            }
        }
        if (notify) {
            condition_.notify_all();
        }
    }

    [[nodiscard]] TaskStatus status() const {
        const std::lock_guard lock(mutex_);
        return status_;
    }

    [[nodiscard]] bool finished() const {
        return finished(status());
    }

    [[nodiscard]] std::optional<Result> result() const {
        const std::lock_guard lock(mutex_);
        return result_;
    }

    Result wait() {
        {
            std::unique_lock lock(mutex_);
            if (status_ == TaskStatus::pending) {
                lock.unlock();
                start();
                lock.lock();
            }
            condition_.wait(lock, [this]() { return finished(status_); });
            return result_.value_or(Result{});
        }
    }

    Result wait_scheduled() {
        std::unique_lock lock(mutex_);
        condition_.wait(lock, [this]() { return finished(status_); });
        return result_.value_or(Result{});
    }

private:
    bool claim() {
        const std::lock_guard lock(mutex_);
        if (status_ != TaskStatus::pending) {
            return false;
        }
        status_ = TaskStatus::running;
        return true;
    }

    void execute(std::stop_token token) {
        const AsyncOutcome<Result> outcome = runner_(token);
        const TaskStatus status = token.stop_requested() || outcome.cancelled
                                      ? TaskStatus::cancelled
                                      : (outcome.succeeded
                                             ? TaskStatus::succeeded
                                             : TaskStatus::failed);
        {
            const std::lock_guard lock(mutex_);
            result_ = outcome.result;
            status_ = status;
        }
        condition_.notify_all();
    }

    [[nodiscard]] static bool finished(TaskStatus status) {
        return status == TaskStatus::succeeded || status == TaskStatus::failed
            || status == TaskStatus::cancelled;
    }

    Runner runner_;
    mutable std::mutex mutex_;
    std::condition_variable condition_;
    std::stop_source stop_source_;
    TaskStatus status_{TaskStatus::pending};
    std::optional<Result> result_;
    std::jthread worker_;
};

}  // namespace crystal::ide::detail
