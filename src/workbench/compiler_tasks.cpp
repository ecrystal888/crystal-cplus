#include "crystal/ide/compiler.hpp"

#include <exception>
#include <utility>

namespace crystal::ide {

CompileAndRunResult CompileAndRunService::run(const CompileAndRunRequest& request) {
    CompileAndRunResult result;
    BuildRequest build_request = request.build;
    RunRequest run_request = request.run;
    auto cancellation = build_request.cancellation
                            ? build_request.cancellation
                            : run_request.cancellation;
    if (!cancellation) {
        cancellation = std::make_shared<std::atomic_bool>(false);
    }
    build_request.cancellation = cancellation;
    run_request.cancellation = cancellation;

    result.build = CompilerService::build(build_request);
    if (!result.build.success) {
        result.error_message = result.build.error_message.empty()
                                 ? "build failed"
                                 : result.build.error_message;
        return result;
    }
    if (cancellation->load()) {
        result.error_message = "task cancelled before program execution";
        return result;
    }

    run_request.executable = build_request.output;
    result.run = ProgramRunner::run(run_request);
    if (!result.run->started) {
        result.error_message = result.run->error_message.empty()
                                 ? "program did not start"
                                 : result.run->error_message;
    } else if (result.run->termination_reason == ProcessTerminationReason::cancelled) {
        result.error_message = "program cancelled";
    } else if (result.run->timed_out) {
        result.error_message = "program timed out";
    } else if (result.run->termination_reason != ProcessTerminationReason::exited) {
        result.error_message = "program execution failed";
    } else if (result.run->exit_code != 0) {
        result.error_message = "program exited with code "
                             + std::to_string(result.run->exit_code);
    } else {
        result.success = true;
    }
    return result;
}

struct BuildTask::State {
    mutable std::mutex mutex;
    std::condition_variable condition;
    BuildRequest request;
    std::shared_ptr<std::atomic_bool> cancellation =
        std::make_shared<std::atomic_bool>(false);
    BuildTaskStatus status{BuildTaskStatus::pending};
    std::optional<BuildResult> result;
};

namespace {

bool task_finished(BuildTaskStatus status) {
    return status == BuildTaskStatus::succeeded
        || status == BuildTaskStatus::failed
        || status == BuildTaskStatus::cancelled;
}

}  // namespace

BuildTask::BuildTask(BuildRequest request)
    : state_(std::make_shared<State>()) {
    state_->request = std::move(request);
}

BuildTask::~BuildTask() {
    cancel();
}

bool BuildTask::start() {
    {
        const std::lock_guard lock(state_->mutex);
        if (state_->status != BuildTaskStatus::pending) {
            return false;
        }
        state_->status = BuildTaskStatus::running;
        state_->request.cancellation = state_->cancellation;
    }
    try {
        worker_ = std::jthread([state = state_]() {
            BuildResult build = CompilerService::build(state->request);
            const bool cancelled = state->cancellation->load()
                                || build.process.termination_reason
                                       == ProcessTerminationReason::cancelled;
            const BuildTaskStatus status = cancelled
                                             ? BuildTaskStatus::cancelled
                                             : (build.success
                                                    ? BuildTaskStatus::succeeded
                                                    : BuildTaskStatus::failed);
            {
                const std::lock_guard lock(state->mutex);
                state->result = std::move(build);
                state->status = status;
            }
            state->condition.notify_all();
        });
    } catch (const std::exception& error) {
        BuildResult result;
        result.error_message = "cannot start build worker: " + std::string(error.what());
        {
            const std::lock_guard lock(state_->mutex);
            state_->result = std::move(result);
            state_->status = BuildTaskStatus::failed;
        }
        state_->condition.notify_all();
        return false;
    }
    return true;
}

void BuildTask::cancel() {
    bool notify = false;
    {
        const std::lock_guard lock(state_->mutex);
        state_->cancellation->store(true);
        if (state_->status == BuildTaskStatus::pending) {
            BuildResult result;
            result.error_message = "build cancelled before start";
            state_->result = std::move(result);
            state_->status = BuildTaskStatus::cancelled;
            notify = true;
        }
    }
    if (notify) {
        state_->condition.notify_all();
    }
}

BuildTaskStatus BuildTask::status() const {
    const std::lock_guard lock(state_->mutex);
    return state_->status;
}

bool BuildTask::finished() const {
    return task_finished(status());
}

std::optional<BuildResult> BuildTask::result() const {
    const std::lock_guard lock(state_->mutex);
    return state_->result;
}

BuildResult BuildTask::wait() {
    {
        std::unique_lock lock(state_->mutex);
        if (state_->status == BuildTaskStatus::pending) {
            lock.unlock();
            start();
            lock.lock();
        }
        state_->condition.wait(lock, [this]() {
            return task_finished(state_->status);
        });
        return state_->result.value_or(BuildResult{});
    }
}

struct CompileAndRunTask::State {
    mutable std::mutex mutex;
    std::condition_variable condition;
    CompileAndRunRequest request;
    std::shared_ptr<std::atomic_bool> cancellation =
        std::make_shared<std::atomic_bool>(false);
    BuildTaskStatus status{BuildTaskStatus::pending};
    std::optional<CompileAndRunResult> result;
};

CompileAndRunTask::CompileAndRunTask(CompileAndRunRequest request)
    : state_(std::make_shared<State>()) {
    state_->request = std::move(request);
}

CompileAndRunTask::~CompileAndRunTask() {
    cancel();
}

bool CompileAndRunTask::start() {
    {
        const std::lock_guard lock(state_->mutex);
        if (state_->status != BuildTaskStatus::pending) {
            return false;
        }
        state_->status = BuildTaskStatus::running;
        state_->request.build.cancellation = state_->cancellation;
        state_->request.run.cancellation = state_->cancellation;
    }
    try {
        worker_ = std::jthread([state = state_]() {
            CompileAndRunResult operation =
                CompileAndRunService::run(state->request);
            const bool cancelled = state->cancellation->load();
            const BuildTaskStatus status = cancelled
                                             ? BuildTaskStatus::cancelled
                                             : (operation.success
                                                    ? BuildTaskStatus::succeeded
                                                    : BuildTaskStatus::failed);
            {
                const std::lock_guard lock(state->mutex);
                state->result = std::move(operation);
                state->status = status;
            }
            state->condition.notify_all();
        });
    } catch (const std::exception& error) {
        CompileAndRunResult result;
        result.error_message =
            "cannot start compile-and-run worker: " + std::string(error.what());
        {
            const std::lock_guard lock(state_->mutex);
            state_->result = std::move(result);
            state_->status = BuildTaskStatus::failed;
        }
        state_->condition.notify_all();
        return false;
    }
    return true;
}

void CompileAndRunTask::cancel() {
    bool notify = false;
    {
        const std::lock_guard lock(state_->mutex);
        state_->cancellation->store(true);
        if (state_->status == BuildTaskStatus::pending) {
            CompileAndRunResult result;
            result.error_message = "compile-and-run cancelled before start";
            state_->result = std::move(result);
            state_->status = BuildTaskStatus::cancelled;
            notify = true;
        }
    }
    if (notify) {
        state_->condition.notify_all();
    }
}

BuildTaskStatus CompileAndRunTask::status() const {
    const std::lock_guard lock(state_->mutex);
    return state_->status;
}

bool CompileAndRunTask::finished() const {
    return task_finished(status());
}

std::optional<CompileAndRunResult> CompileAndRunTask::result() const {
    const std::lock_guard lock(state_->mutex);
    return state_->result;
}

CompileAndRunResult CompileAndRunTask::wait() {
    {
        std::unique_lock lock(state_->mutex);
        if (state_->status == BuildTaskStatus::pending) {
            lock.unlock();
            start();
            lock.lock();
        }
        state_->condition.wait(lock, [this]() {
            return task_finished(state_->status);
        });
        return state_->result.value_or(CompileAndRunResult{});
    }
}

}  // namespace crystal::ide
