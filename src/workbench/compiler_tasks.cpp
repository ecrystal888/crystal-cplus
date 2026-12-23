#include "crystal/ide/compiler.hpp"

#include "async_operation.hpp"

#include <exception>

namespace crystal::ide {

namespace {

bool build_cancelled(const BuildResult& result, std::stop_token token) {
    return token.stop_requested()
        || result.process.termination_reason == ProcessTerminationReason::cancelled;
}

}  // namespace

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
    if (build_request.stop_token.stop_possible()) {
        run_request.stop_token = build_request.stop_token;
    }

    result.build = CompilerService::build(build_request);
    if (!result.build.success) {
        result.error_code = result.build.error_code;
        result.error_message = result.build.error_message.empty()
                                 ? "build failed"
                                 : result.build.error_message;
        return result;
    }
    if (cancellation->load()
        || build_request.stop_token.stop_requested()) {
        result.error_code = ErrorCode::cancelled;
        result.error_message = "task cancelled before program execution";
        return result;
    }

    run_request.executable = build_request.output;
    result.run = ProgramRunner::run(run_request);
    if (!result.run->started) {
        result.error_code = ErrorCode::process_launch_failed;
        result.error_message = result.run->error_message.empty()
                                 ? "program did not start"
                                 : result.run->error_message;
    } else if (result.run->termination_reason == ProcessTerminationReason::cancelled) {
        result.error_code = ErrorCode::cancelled;
        result.error_message = "program cancelled";
    } else if (result.run->timed_out) {
        result.error_code = ErrorCode::process_timeout;
        result.error_message = "program timed out";
    } else if (result.run->termination_reason != ProcessTerminationReason::exited) {
        result.error_code = ErrorCode::internal_error;
        result.error_message = "program execution failed";
    } else if (result.run->exit_code != 0) {
        result.error_code = ErrorCode::execution_failed;
        result.error_message = "program exited with code "
                             + std::to_string(result.run->exit_code);
    } else {
        result.success = true;
    }
    return result;
}

struct BuildTask::Impl final {
    explicit Impl(BuildRequest request)
        : operation([request = std::move(request)](std::stop_token token) mutable {
              request.stop_token = token;
              detail::AsyncOutcome<BuildResult> outcome;
              try {
                  outcome.result = CompilerService::build(request);
                  outcome.succeeded = outcome.result.success;
                  outcome.cancelled = build_cancelled(outcome.result, token);
              } catch (const std::exception& error) {
                  outcome.result.error_message =
                      std::string("build task failed: ") + error.what();
                  outcome.succeeded = false;
              }
              return outcome;
          }) {}

    detail::AsyncOperation<BuildResult> operation;
};

BuildTask::BuildTask(BuildRequest request)
    : impl_(std::make_shared<Impl>(std::move(request))) {}

BuildTask::~BuildTask() = default;

bool BuildTask::start() {
    return impl_->operation.start();
}

bool BuildTask::execute_inline() {
    return impl_->operation.execute_inline();
}

void BuildTask::cancel() {
    impl_->operation.cancel();
}

BuildTaskStatus BuildTask::status() const {
    return impl_->operation.status();
}

bool BuildTask::finished() const {
    return impl_->operation.finished();
}

std::optional<BuildResult> BuildTask::result() const {
    return impl_->operation.result();
}

BuildResult BuildTask::wait() {
    return impl_->operation.wait();
}

BuildResult BuildTask::wait_scheduled() {
    return impl_->operation.wait_scheduled();
}

struct CompileAndRunTask::Impl final {
    explicit Impl(CompileAndRunRequest request)
        : operation([request = std::move(request)](std::stop_token token) mutable {
              request.build.stop_token = token;
              request.run.stop_token = token;
              detail::AsyncOutcome<CompileAndRunResult> outcome;
              try {
                  outcome.result = CompileAndRunService::run(request);
                  outcome.succeeded = outcome.result.success;
                  outcome.cancelled = token.stop_requested()
                                   || (outcome.result.run
                                       && outcome.result.run->termination_reason
                                              == ProcessTerminationReason::cancelled)
                                   || outcome.result.build.process.termination_reason
                                          == ProcessTerminationReason::cancelled;
              } catch (const std::exception& error) {
                  outcome.result.error_message =
                      std::string("compile-and-run task failed: ") + error.what();
                  outcome.succeeded = false;
              }
              return outcome;
          }) {}

    detail::AsyncOperation<CompileAndRunResult> operation;
};

CompileAndRunTask::CompileAndRunTask(CompileAndRunRequest request)
    : impl_(std::make_shared<Impl>(std::move(request))) {}

CompileAndRunTask::~CompileAndRunTask() = default;

bool CompileAndRunTask::start() {
    return impl_->operation.start();
}

bool CompileAndRunTask::execute_inline() {
    return impl_->operation.execute_inline();
}

void CompileAndRunTask::cancel() {
    impl_->operation.cancel();
}

BuildTaskStatus CompileAndRunTask::status() const {
    return impl_->operation.status();
}

bool CompileAndRunTask::finished() const {
    return impl_->operation.finished();
}

std::optional<CompileAndRunResult> CompileAndRunTask::result() const {
    return impl_->operation.result();
}

CompileAndRunResult CompileAndRunTask::wait() {
    return impl_->operation.wait();
}

CompileAndRunResult CompileAndRunTask::wait_scheduled() {
    return impl_->operation.wait_scheduled();
}

struct RunTask::Impl final {
    explicit Impl(RunRequest request)
        : operation([request = std::move(request)](std::stop_token token) mutable {
              request.stop_token = token;
              detail::AsyncOutcome<ProcessResult> outcome;
              try {
                  outcome.result = ProgramRunner::run(request);
                  outcome.cancelled = token.stop_requested()
                                   || outcome.result.termination_reason
                                          == ProcessTerminationReason::cancelled;
                  outcome.succeeded = outcome.result.started
                                   && outcome.result.termination_reason
                                          == ProcessTerminationReason::exited
                                   && outcome.result.exit_code == 0;
              } catch (const std::exception& error) {
                  outcome.result.error_message =
                      std::string("run task failed: ") + error.what();
                  outcome.succeeded = false;
              }
              return outcome;
          }) {}

    detail::AsyncOperation<ProcessResult> operation;
};

RunTask::RunTask(RunRequest request)
    : impl_(std::make_shared<Impl>(std::move(request))) {}

RunTask::~RunTask() = default;

bool RunTask::start() {
    return impl_->operation.start();
}

bool RunTask::execute_inline() {
    return impl_->operation.execute_inline();
}

void RunTask::cancel() {
    impl_->operation.cancel();
}

TaskStatus RunTask::status() const {
    return impl_->operation.status();
}

bool RunTask::finished() const {
    return impl_->operation.finished();
}

std::optional<ProcessResult> RunTask::result() const {
    return impl_->operation.result();
}

ProcessResult RunTask::wait() {
    return impl_->operation.wait();
}

ProcessResult RunTask::wait_scheduled() {
    return impl_->operation.wait_scheduled();
}

}  // namespace crystal::ide
