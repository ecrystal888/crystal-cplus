#include "crystal/ide/project.hpp"

#include "async_operation.hpp"

#include <exception>
#include <utility>

namespace crystal::ide {

struct ProjectBuildTask::Impl final {
    explicit Impl(ProjectBuildRequest request)
        : operation([request = std::move(request)](std::stop_token token) mutable {
              request.stop_token = token;
              detail::AsyncOutcome<ProjectBuildResult> outcome;
              try {
                  outcome.result = ProjectBuildService::build(request);
                  outcome.succeeded = outcome.result.success;
                  outcome.cancelled = token.stop_requested()
                                   || (request.cancellation
                                       && request.cancellation->load());
              } catch (const std::exception& error) {
                  outcome.result.error_message =
                      std::string("project build task failed: ") + error.what();
                  outcome.succeeded = false;
              }
              return outcome;
          }) {}

    detail::AsyncOperation<ProjectBuildResult> operation;
};

ProjectBuildTask::ProjectBuildTask(ProjectBuildRequest request)
    : impl_(std::make_shared<Impl>(std::move(request))) {}

ProjectBuildTask::~ProjectBuildTask() = default;

bool ProjectBuildTask::start() {
    return impl_->operation.start();
}

bool ProjectBuildTask::execute_inline() {
    return impl_->operation.execute_inline();
}

void ProjectBuildTask::cancel() {
    impl_->operation.cancel();
}

TaskStatus ProjectBuildTask::status() const {
    return impl_->operation.status();
}

bool ProjectBuildTask::finished() const {
    return impl_->operation.finished();
}

std::optional<ProjectBuildResult> ProjectBuildTask::result() const {
    return impl_->operation.result();
}

ProjectBuildResult ProjectBuildTask::wait() {
    return impl_->operation.wait();
}

ProjectBuildResult ProjectBuildTask::wait_scheduled() {
    return impl_->operation.wait_scheduled();
}

}  // namespace crystal::ide
