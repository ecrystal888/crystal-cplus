#include "main_window.hpp"

#include <QAbstractItemView>
#include <QComboBox>
#include <QCloseEvent>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcessEnvironment>
#include <QProgressBar>
#include <QPushButton>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QStringList>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace crystal::ide::gui {

namespace {

constexpr qint64 maximum_editor_bytes = 4LL * 1024LL * 1024LL;
constexpr int maximum_diagnostic_rows = 2000;

[[nodiscard]] std::filesystem::path path_from_qstring(const QString& value) {
#ifdef _WIN32
    return std::filesystem::path(value.toStdWString());
#else
    return std::filesystem::path(value.toStdString());
#endif
}

[[nodiscard]] QString qstring_from_path(const std::filesystem::path& value) {
#ifdef _WIN32
    return QString::fromStdWString(value.wstring());
#else
    return QString::fromStdString(value.string());
#endif
}

[[nodiscard]] QString qstring_from_utf8(std::string_view value) {
    return QString::fromUtf8(
        value.data(),
        static_cast<qsizetype>(value.size()));
}

[[nodiscard]] QString severity_name(DiagnosticSeverity severity) {
    switch (severity) {
    case DiagnosticSeverity::fatal_error: return QStringLiteral("fatal");
    case DiagnosticSeverity::error: return QStringLiteral("error");
    case DiagnosticSeverity::warning: return QStringLiteral("warning");
    case DiagnosticSeverity::note: return QStringLiteral("note");
    }
    return QStringLiteral("error");
}

[[nodiscard]] QString task_status_name(TaskStatus status) {
    switch (status) {
    case TaskStatus::pending: return QStringLiteral("pending");
    case TaskStatus::running: return QStringLiteral("running");
    case TaskStatus::succeeded: return QStringLiteral("succeeded");
    case TaskStatus::failed: return QStringLiteral("failed");
    case TaskStatus::cancelled: return QStringLiteral("cancelled");
    }
    return QStringLiteral("unknown");
}

[[nodiscard]] std::string display_name(const std::filesystem::path& path) {
    const std::u8string value = path.filename().u8string();
    return std::string(value.begin(), value.end());
}

}  // namespace

MainWindow::MainWindow(
    std::shared_ptr<ApplicationPort> application,
    QWidget* parent)
    : QMainWindow(parent),
      application_(std::move(application)) {
    if (!application_) {
        throw std::invalid_argument("application port is required");
    }
    setWindowTitle(QStringLiteral("Crystal C++ IDE"));
    resize(1100, 760);
    build_ui();
    refresh_toolchains();
}

MainWindow::~MainWindow() {
    if (poll_timer_ != nullptr) {
        poll_timer_->stop();
    }
    if (active_task_ != 0) {
        static_cast<void>(application_->cancel_task(active_task_));
    }
}

void MainWindow::build_ui() {
    auto* central = new QWidget(this);
    auto* layout = new QVBoxLayout(central);

    auto* file_row = new QHBoxLayout();
    source_path_ = new QLineEdit(central);
    source_path_->setReadOnly(true);
    source_path_->setPlaceholderText(
        QStringLiteral("Open a C or C++ source file"));
    browse_button_ = new QPushButton(QStringLiteral("Open source..."), central);
    file_row->addWidget(source_path_, 1);
    file_row->addWidget(browse_button_);
    layout->addLayout(file_row);

    auto* action_row = new QHBoxLayout();
    toolchain_combo_ = new QComboBox(central);
    toolchain_combo_->setMinimumWidth(240);
    configuration_combo_ = new QComboBox(central);
    configuration_combo_->addItem(
        QStringLiteral("Debug"),
        static_cast<int>(ApplicationBuildConfiguration::debug));
    configuration_combo_->addItem(
        QStringLiteral("Release"),
        static_cast<int>(ApplicationBuildConfiguration::release));
    configuration_combo_->setCurrentIndex(1);
    refresh_button_ = new QPushButton(
        QStringLiteral("Refresh toolchains"), central);
    run_button_ = new QPushButton(
        QStringLiteral("Compile and run"), central);
    cancel_button_ = new QPushButton(QStringLiteral("Cancel"), central);
    cancel_button_->setEnabled(false);
    action_row->addWidget(new QLabel(QStringLiteral("Toolchain:"), central));
    action_row->addWidget(toolchain_combo_, 1);
    action_row->addWidget(
        new QLabel(QStringLiteral("Configuration:"), central));
    action_row->addWidget(configuration_combo_);
    action_row->addWidget(refresh_button_);
    action_row->addStretch(1);
    action_row->addWidget(run_button_);
    action_row->addWidget(cancel_button_);
    layout->addLayout(action_row);

    editor_ = new QPlainTextEdit(central);
    editor_->setReadOnly(true);
    editor_->setPlaceholderText(
        QStringLiteral("Source preview (read-only in this preview)"));
    layout->addWidget(editor_, 3);

    auto* bottom = new QHBoxLayout();
    auto* output_column = new QVBoxLayout();
    output_column->addWidget(
        new QLabel(QStringLiteral("Program output"), central));
    output_ = new QPlainTextEdit(central);
    output_->setReadOnly(true);
    output_->setMaximumBlockCount(10000);
    output_column->addWidget(output_, 1);

    auto* diagnostic_column = new QVBoxLayout();
    diagnostic_column->addWidget(
        new QLabel(QStringLiteral("Diagnostics"), central));
    diagnostics_ = new QTableWidget(0, 5, central);
    diagnostics_->setHorizontalHeaderLabels({
        QStringLiteral("Severity"),
        QStringLiteral("File"),
        QStringLiteral("Line"),
        QStringLiteral("Column"),
        QStringLiteral("Message"),
    });
    diagnostics_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    diagnostics_->setSelectionBehavior(QAbstractItemView::SelectRows);
    diagnostics_->setSelectionMode(QAbstractItemView::SingleSelection);
    diagnostics_->verticalHeader()->setVisible(false);
    diagnostics_->horizontalHeader()->setStretchLastSection(true);
    diagnostics_->setColumnWidth(0, 90);
    diagnostics_->setColumnWidth(1, 280);
    diagnostics_->setColumnWidth(2, 70);
    diagnostics_->setColumnWidth(3, 80);
    diagnostic_column->addWidget(diagnostics_, 1);
    bottom->addLayout(output_column, 1);
    bottom->addLayout(diagnostic_column, 1);
    layout->addLayout(bottom, 2);

    auto* status_row = new QHBoxLayout();
    status_label_ = new QLabel(
        QStringLiteral("Ready to open a source file"), central);
    progress_ = new QProgressBar(central);
    progress_->setRange(0, 100);
    progress_->setValue(0);
    progress_->setTextVisible(true);
    status_row->addWidget(status_label_, 1);
    status_row->addWidget(progress_);
    layout->addLayout(status_row);

    setCentralWidget(central);

    poll_timer_ = new QTimer(this);
    poll_timer_->setInterval(50);
    connect(poll_timer_, &QTimer::timeout, this, [this]() { poll_tasks(); });
    connect(browse_button_, &QPushButton::clicked, this, [this]() {
        choose_source();
    });
    connect(refresh_button_, &QPushButton::clicked, this, [this]() {
        refresh_toolchains();
    });
    connect(run_button_, &QPushButton::clicked, this, [this]() {
        compile_and_run();
    });
    connect(cancel_button_, &QPushButton::clicked, this, [this]() {
        cancel_task();
    });
    connect(
        diagnostics_,
        &QTableWidget::cellDoubleClicked,
        this,
        [this](int row, int) { jump_to_diagnostic(row); });
    connect(
        toolchain_combo_,
        &QComboBox::currentIndexChanged,
        this,
        [this](int) { set_busy(active_task_ != 0); });
}

void MainWindow::choose_source() {
    const QString file = QFileDialog::getOpenFileName(
        this,
        QStringLiteral("Open C or C++ source"),
        selected_source_.empty()
            ? QString()
            : qstring_from_path(selected_source_.parent_path()),
        QStringLiteral(
            "C and C++ source (*.c *.cc *.cpp *.cxx);;All files (*.*)"));
    if (file.isEmpty()) {
        return;
    }
    QString error;
    if (!load_file(path_from_qstring(file), error, true)) {
        QMessageBox::warning(
            this, QStringLiteral("Cannot open source"), error);
    }
}

bool MainWindow::load_file(
    const std::filesystem::path& path,
    QString& error,
    bool select_source) {
    const QFileInfo info(qstring_from_path(path));
    if (!info.isFile()) {
        error = QStringLiteral("The selected path is not a file.");
        return false;
    }
    QFile file(info.filePath());
    if (!file.open(QIODevice::ReadOnly)) {
        error = QStringLiteral("Cannot read %1: %2")
                    .arg(info.fileName(), file.errorString());
        return false;
    }
    if (file.size() > maximum_editor_bytes) {
        error = QStringLiteral("The selected file exceeds the 4 MiB preview limit.");
        return false;
    }
    const QByteArray bytes = file.read(maximum_editor_bytes + 1);
    if (file.error() != QFileDevice::NoError) {
        error = QStringLiteral("Cannot completely read %1: %2")
                    .arg(info.fileName(), file.errorString());
        return false;
    }
    if (bytes.size() > maximum_editor_bytes) {
        error = QStringLiteral("The selected file exceeds the 4 MiB preview limit.");
        return false;
    }
    if (bytes.contains('\0')) {
        error = QStringLiteral("Binary files are not supported by the source preview.");
        return false;
    }
    editor_->setPlainText(QString::fromUtf8(bytes));
    editor_->moveCursor(QTextCursor::Start);
    editor_->setExtraSelections(QList<QTextEdit::ExtraSelection>{});
    if (select_source) {
        selected_source_ = path;
        source_path_->setText(
            QDir::toNativeSeparators(qstring_from_path(path)));
        status_label_->setText(
            QStringLiteral("Opened %1").arg(info.fileName()));
    }
    set_busy(active_task_ != 0);
    return true;
}

void MainWindow::refresh_toolchains() {
    if (refreshing_) {
        return;
    }
    refreshing_ = true;
    refresh_button_->setEnabled(false);
    run_button_->setEnabled(false);
    status_label_->setText(QStringLiteral("Discovering toolchains..."));

    auto application = application_;
    auto* watcher = new QFutureWatcher<
        Result<ApplicationToolchainCatalog>>(this);
    connect(
        watcher,
        &QFutureWatcherBase::finished,
        this,
        [this, watcher]() {
            apply_toolchain_catalog(watcher->result());
            watcher->deleteLater();
        });
    watcher->setFuture(QtConcurrent::run(
        [application]() {
            auto catalog = application->toolchain_catalog();
            if ((!catalog && catalog.error().code == ErrorCode::not_found)
                || (catalog && catalog->toolchains.empty())) {
                QProcessEnvironment environment =
                    QProcessEnvironment::systemEnvironment();
                std::vector<std::filesystem::path> search_paths;
                const QString mingw =
                    environment.value(QStringLiteral("CRYSTAL_MINGW_ROOT"));
                if (!mingw.isEmpty()) {
                    search_paths.push_back(
                        path_from_qstring(mingw) / "bin");
                }
                const QString path = environment.value(QStringLiteral("PATH"));
                const QStringList entries =
                    path.split(QDir::listSeparator(), Qt::SkipEmptyParts);
                for (const QString& entry : entries) {
                    const std::filesystem::path directory =
                        path_from_qstring(entry);
                    search_paths.push_back(
                        directory.filename() == "bin"
                            ? directory
                            : directory / "bin");
                }
                const auto discovered =
                    application->discover_toolchains(search_paths);
                if (discovered) {
                    catalog = application->toolchain_catalog();
                }
            }
            return catalog;
        }));
}

void MainWindow::apply_toolchain_catalog(
    Result<ApplicationToolchainCatalog> catalog) {
    refreshing_ = false;
    toolchain_combo_->clear();
    refresh_button_->setEnabled(true);
    if (!catalog) {
        status_label_->setText(
            QStringLiteral("Toolchain unavailable: %1")
                .arg(qstring_from_utf8(catalog.error().message)));
        set_busy(active_task_ != 0);
        return;
    }

    int default_index = -1;
    for (const ApplicationToolchain& toolchain : catalog->toolchains) {
        if (!toolchain.enabled) {
            continue;
        }
        toolchain_combo_->addItem(
            qstring_from_utf8(toolchain.name),
            QString::fromStdString(toolchain.id));
        const int index = toolchain_combo_->count() - 1;
        if (toolchain.id == catalog->default_toolchain_id) {
            default_index = index;
        }
    }
    if (toolchain_combo_->count() > 0) {
        toolchain_combo_->setCurrentIndex(
            default_index >= 0 ? default_index : 0);
        status_label_->setText(
            toolchain_combo_->count() == 1
                ? QStringLiteral("One toolchain ready")
                : QStringLiteral("%1 toolchains ready")
                      .arg(toolchain_combo_->count()));
    } else {
        status_label_->setText(
            QStringLiteral("No enabled toolchain was found"));
    }
    set_busy(active_task_ != 0);
}

void MainWindow::compile_and_run() {
    if (active_task_ != 0) {
        return;
    }
    if (selected_source_.empty()) {
        choose_source();
        if (selected_source_.empty()) {
            return;
        }
    }
    const QString toolchain_id = toolchain_combo_->currentData().toString();
    if (toolchain_id.isEmpty()) {
        QMessageBox::information(
            this,
            QStringLiteral("No toolchain"),
            QStringLiteral("Refresh toolchains before compiling."));
        return;
    }

    ApplicationCompileAndRunCommand command;
    command.build.source = selected_source_;
    command.build.output = selected_source_;
#ifdef _WIN32
    command.build.output.replace_extension(".exe");
#else
    command.build.output.replace_extension();
#endif
    command.build.toolchain_id = toolchain_id.toStdString();
    command.build.configuration =
        static_cast<ApplicationBuildConfiguration>(
            configuration_combo_->currentData().toInt());
    command.build.working_directory = selected_source_.parent_path();
    command.build.label = "compile and run " + display_name(selected_source_);
    command.run_working_directory = selected_source_.parent_path();
    command.label = command.build.label;

    auto submitted = application_->compile_and_run(std::move(command));
    if (!submitted) {
        QMessageBox::warning(
            this,
            QStringLiteral("Cannot start build"),
            qstring_from_utf8(submitted.error().message));
        return;
    }

    active_task_ = *submitted;
    output_->clear();
    diagnostics_->setRowCount(0);
    progress_->setValue(0);
    status_label_->setText(QStringLiteral("Preparing task %1").arg(active_task_));
    set_busy(true);
    poll_timer_->start();
}

void MainWindow::cancel_task() {
    if (active_task_ == 0) {
        return;
    }
    if (application_->cancel_task(active_task_)) {
        status_label_->setText(QStringLiteral("Cancellation requested"));
        cancel_button_->setEnabled(false);
    }
}

void MainWindow::poll_tasks() {
    for (const ApplicationOutputEvent& event :
         application_->drain_task_output()) {
        if (active_task_ == 0 || event.task_id == active_task_) {
            append_output(event);
        }
    }
    for (const TaskEvent& event : application_->drain_task_events()) {
        if (event.task_id != active_task_) {
            continue;
        }
        status_label_->setText(
            event.message.empty()
                ? task_status_name(event.status)
                : qstring_from_utf8(event.message));
        if (event.total_units > 0) {
            const double ratio =
                static_cast<double>(event.completed_units)
                / static_cast<double>(event.total_units);
            progress_->setValue(std::clamp(
                static_cast<int>(ratio * 100.0), 0, 100));
        }
        if (event.status == TaskStatus::succeeded) {
            progress_->setValue(100);
        }
    }
    if (active_task_ == 0) {
        return;
    }
    const auto outcome = application_->task_outcome(active_task_);
    if (outcome) {
        finish_task(*outcome);
    }
}

void MainWindow::finish_task(const ApplicationTaskOutcome& outcome) {
    poll_timer_->stop();
    active_task_ = 0;
    show_diagnostics(outcome.diagnostics);
    set_busy(false);

    QString summary = outcome.success
                          ? QStringLiteral("Completed successfully")
                          : QStringLiteral("Task %1")
                                .arg(task_status_name(outcome.status));
    if (outcome.run_process && outcome.run_process->started) {
        summary += QStringLiteral("; exit code %1")
                       .arg(outcome.run_process->exit_code);
    } else if (!outcome.error_message.empty()) {
        summary += QStringLiteral(": %1")
                       .arg(qstring_from_utf8(outcome.error_message));
    }
    status_label_->setText(summary);
    progress_->setValue(outcome.success ? 100 : 0);
}

void MainWindow::show_diagnostics(
    const std::vector<Diagnostic>& diagnostics) {
    const int count = static_cast<int>(std::min<std::size_t>(
        diagnostics.size(),
        static_cast<std::size_t>(maximum_diagnostic_rows)));
    diagnostics_->setUpdatesEnabled(false);
    diagnostics_->setRowCount(count);
    for (int row = 0; row < count; ++row) {
        const Diagnostic& diagnostic =
            diagnostics[static_cast<std::size_t>(row)];
        diagnostics_->setItem(
            row, 0, new QTableWidgetItem(severity_name(diagnostic.severity)));
        diagnostics_->setItem(
            row, 1, new QTableWidgetItem(qstring_from_utf8(diagnostic.file)));
        diagnostics_->setItem(
            row,
            2,
            new QTableWidgetItem(
                diagnostic.line
                    ? QString::number(*diagnostic.line)
                    : QString()));
        diagnostics_->setItem(
            row,
            3,
            new QTableWidgetItem(
                diagnostic.column
                    ? QString::number(*diagnostic.column)
                    : QString()));
        diagnostics_->setItem(
            row,
            4,
            new QTableWidgetItem(qstring_from_utf8(diagnostic.message)));
    }
    diagnostics_->setUpdatesEnabled(true);
}

void MainWindow::jump_to_diagnostic(int row) {
    if (row < 0 || row >= diagnostics_->rowCount()) {
        return;
    }
    QTableWidgetItem* file_item = diagnostics_->item(row, 1);
    if (file_item == nullptr || file_item->text().isEmpty()) {
        return;
    }
    std::filesystem::path path =
        path_from_qstring(file_item->text());
    if (path.is_relative() && !selected_source_.empty()) {
        path = selected_source_.parent_path() / path;
    }
    QString error;
    if (!load_file(path, error, false)) {
        QMessageBox::warning(
            this, QStringLiteral("Cannot open diagnostic source"), error);
        return;
    }
    const int line = std::max(
        1,
        diagnostics_->item(row, 2) == nullptr
            ? 1
            : diagnostics_->item(row, 2)->text().toInt());
    const int column = std::max(
        1,
        diagnostics_->item(row, 3) == nullptr
            ? 1
            : diagnostics_->item(row, 3)->text().toInt());
    const QTextBlock block =
        editor_->document()->findBlockByNumber(line - 1);
    QTextCursor cursor = block.isValid()
                             ? QTextCursor(block)
                             : QTextCursor(editor_->document());
    cursor.movePosition(
        QTextCursor::Right,
        QTextCursor::MoveAnchor,
        std::max(0, column - 1));
    editor_->setTextCursor(cursor);

    QTextEdit::ExtraSelection selection;
    selection.cursor = QTextCursor(block);
    selection.cursor.movePosition(
        QTextCursor::EndOfBlock,
        QTextCursor::KeepAnchor);
    selection.format.setBackground(palette().highlight());
    selection.format.setForeground(palette().highlightedText());
    editor_->setExtraSelections({selection});
    editor_->ensureCursorVisible();
}

void MainWindow::append_output(const ApplicationOutputEvent& event) {
    QString text = qstring_from_utf8(event.text);
    if (event.stream == ApplicationOutputStream::standard_error) {
        text.prepend(QStringLiteral("[stderr] "));
    }
    output_->appendPlainText(text);
}

void MainWindow::set_busy(bool busy) {
    browse_button_->setEnabled(!busy);
    refresh_button_->setEnabled(
        !busy && !refreshing_);
    toolchain_combo_->setEnabled(!busy);
    configuration_combo_->setEnabled(!busy);
    run_button_->setEnabled(
        !busy && !selected_source_.empty() && toolchain_combo_->count() > 0);
    cancel_button_->setEnabled(busy);
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (poll_timer_ != nullptr) {
        poll_timer_->stop();
    }
    if (active_task_ != 0) {
        static_cast<void>(application_->cancel_task(active_task_));
    }
    QMainWindow::closeEvent(event);
}

}  // namespace crystal::ide::gui
