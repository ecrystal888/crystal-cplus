#include "project_compile.hpp"

#include "project_state.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <semaphore>
#include <system_error>
#include <thread>
#include <utility>

namespace crystal::ide::detail {

namespace {

constexpr std::size_t maximum_parallelism = 16;

std::size_t global_compile_budget() {
    const unsigned int hardware = std::thread::hardware_concurrency();
    const std::size_t available =
        hardware == 0 ? 1 : static_cast<std::size_t>(hardware);
    return std::clamp<std::size_t>(available, 1, maximum_parallelism);
}

std::counting_semaphore<maximum_parallelism>& global_compile_slots() {
    static std::counting_semaphore<maximum_parallelism> slots(
        static_cast<std::ptrdiff_t>(global_compile_budget()));
    return slots;
}

class CompileSlotGuard final {
public:
    CompileSlotGuard() : slots_(global_compile_slots()) {
        slots_.acquire();
    }
    CompileSlotGuard(const CompileSlotGuard&) = delete;
    CompileSlotGuard& operator=(const CompileSlotGuard&) = delete;
    ~CompileSlotGuard() {
        slots_.release();
    }

private:
    std::counting_semaphore<maximum_parallelism>& slots_;
};

std::size_t effective_parallelism(std::size_t requested) {
    if (requested != 0) {
        return std::clamp<std::size_t>(requested, 1, maximum_parallelism);
    }
    const unsigned int hardware = std::thread::hardware_concurrency();
    const std::size_t automatic =
        hardware == 0 ? 1 : static_cast<std::size_t>(hardware);
    return std::clamp<std::size_t>(std::min<std::size_t>(4, automatic), 1,
                                   maximum_parallelism);
}

void verify_source_unchanged(
    const UnitCompilePlan& plan,
    BuildResult& result) {
    if (!result.success) {
        return;
    }
    std::string error;
    const long long timestamp = source_timestamp(plan.source, error);
    FileContentSignature content;
    if (!error.empty()
        || !file_content_signature(plan.source, content, error)
        || timestamp != plan.timestamp
        || content.size != plan.source_size
        || content.hash != plan.source_hash) {
        result.success = false;
        result.error_code = ErrorCode::conflict;
        result.error_message = error.empty()
                                   ? "source changed during compilation: "
                                         + plan.source_relative
                                   : error;
    }
}

}  // namespace

std::vector<std::optional<UnitCompileOutcome>> compile_project_units(
    const std::vector<UnitCompilePlan>& plans,
    const ProjectBuildRequest& project_request,
    std::size_t requested_parallelism,
    UnitCompletionCallback on_unit_completed) {
    std::vector<std::optional<UnitCompileOutcome>> outcomes(plans.size());
    std::size_t compile_count = 0;
    for (const UnitCompilePlan& plan : plans) {
        if (plan.needs_compile) {
            ++compile_count;
        }
    }
    if (compile_count == 0) {
        return outcomes;
    }

    std::mutex callback_mutex;
    std::atomic<std::size_t> next{0};
    const auto worker = [&]() {
        while (true) {
            const std::size_t index = next.fetch_add(1);
            if (index >= plans.size()) {
                return;
            }
            const UnitCompilePlan& plan = plans[index];
            if (!plan.needs_compile) {
                continue;
            }
            BuildRequest request = plan.request;
            request.cancellation = project_request.cancellation;
            request.stop_token = project_request.stop_token;
            request.timeout_milliseconds = project_request.timeout_milliseconds;
            request.on_standard_output =
                [&callback_mutex, &project_request](std::string_view output) {
                    const std::lock_guard lock(callback_mutex);
                    if (project_request.on_standard_output) {
                        project_request.on_standard_output(output);
                    }
                };
            request.on_standard_error =
                [&callback_mutex, &project_request](std::string_view output) {
                    const std::lock_guard lock(callback_mutex);
                    if (project_request.on_standard_error) {
                        project_request.on_standard_error(output);
                    }
                };
            CompileSlotGuard slot;
            BuildResult result;
            std::filesystem::file_time_type compile_started{};
            std::uint64_t elapsed = 0;
            const bool cancelled_before_start =
                request.stop_token.stop_requested()
                || (request.cancellation && request.cancellation->load());
            if (cancelled_before_start) {
                result.error_code = ErrorCode::cancelled;
                result.error_message = "compiler cancelled";
                result.process.termination_reason =
                    ProcessTerminationReason::cancelled;
            } else {
                compile_started = std::filesystem::file_time_type::clock::now();
                result = CompilerService::build(request);
                verify_source_unchanged(plan, result);
                const auto finished = std::filesystem::file_time_type::clock::now();
                elapsed = static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        finished - compile_started)
                        .count());
            }
            {
                const std::lock_guard lock(callback_mutex);
                if (on_unit_completed) {
                    on_unit_completed(plan, result, elapsed);
                }
            }
            outcomes[index] = UnitCompileOutcome{
                .result = std::move(result),
                .compile_started = compile_started,
            };
        }
    };

    const std::size_t worker_count =
        std::min(effective_parallelism(requested_parallelism), compile_count);
    if (worker_count == 1) {
        worker();
        return outcomes;
    }
    std::vector<std::jthread> workers;
    workers.reserve(worker_count);
    for (std::size_t index = 0; index < worker_count; ++index) {
        workers.emplace_back([&worker]() { worker(); });
    }
    for (std::jthread& worker_thread : workers) {
        worker_thread.join();
    }
    return outcomes;
}

}  // namespace crystal::ide::detail
