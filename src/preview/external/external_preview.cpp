#include "preview/external/external_preview.hpp"

#include "preview/external/external_handler.hpp"
#include <lvgl.h>
#include <spdlog/spdlog.h>
#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
#endif

namespace files {
namespace {

class ExternalPreviewPage : public PreviewPage {
public:
    ExternalPreviewPage(FileEntry file, ExternalHandler handler)
        : _file(std::move(file)), _handler(std::move(handler)), _title(_file.name.empty() ? _file.path : _file.name)
    {
    }

    ~ExternalPreviewPage() override
    {
        stopChild();
    }

    const std::string& title() const override
    {
        return _title;
    }

    void attach(lv_obj_t* parent) override
    {
        (void)parent;
        if (!_started) {
            _started = true;
            launch();
        }
    }

    void detach() override
    {
        stopChild();
    }

    void onKey(uint32_t key, FilesRouter& router) override
    {
        // While the app runs it reads the keyboard itself.
        if (_finished && key == '\x1b') {
            router.back();
        }
    }

    void tick(uint32_t nowMs) override
    {
        (void)nowMs;
        poll();
    }

    bool shouldClose() const override
    {
        return _finished;
    }

    bool suspendsHostRendering() const override
    {
        return _started && !_finished;
    }

    bool capturesInput() const override
    {
        return _started && !_finished;
    }

private:
    FileEntry _file;
    ExternalHandler _handler;
    std::string _title;
    bool _started  = false;
    bool _finished = false;
#if defined(__unix__) || defined(__APPLE__)
    pid_t _pid = -1;
#endif

    void launch()
    {
#if defined(__unix__) || defined(__APPLE__)
        std::vector<std::string> args = buildExternalArgv(_handler, _file.path);
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (std::string& arg : args) {
            argv.push_back(arg.data());
        }
        argv.push_back(nullptr);

        // Build the environment before fork: the child may only call
        // async-signal-safe functions, and Files runs other threads.
        std::vector<std::string> current_environment;
        for (char** var = environ; var && *var; ++var) {
            current_environment.emplace_back(*var);
        }
        std::vector<std::string> env = buildExternalEnvironment(current_environment);
        std::vector<char*> envp;
        envp.reserve(env.size() + 1);
        for (std::string& var : env) {
            envp.push_back(var.data());
        }
        envp.push_back(nullptr);

        _pid = ::fork();
        if (_pid < 0) {
            spdlog::error("ExternalPreview: fork failed for {}: {}", _handler.name, std::strerror(errno));
            finish();
            return;
        }
        if (_pid == 0) {
            if (!_handler.workDir.empty() && ::chdir(_handler.workDir.c_str()) != 0) {
                // keep the inherited directory
            }
            ::execve(argv[0], argv.data(), envp.data());
            _exit(127);
        }
        spdlog::info("ExternalPreview: opened {} with {} (pid {})", _file.path, _handler.name,
                     static_cast<int>(_pid));
#else
        spdlog::error("ExternalPreview: unsupported on this platform");
        finish();
#endif
    }

    void poll()
    {
#if defined(__unix__) || defined(__APPLE__)
        if (_pid <= 0) {
            return;
        }
        int status         = 0;
        const pid_t result = ::waitpid(_pid, &status, WNOHANG);
        if (result == _pid || (result < 0 && errno != EINTR)) {
            if (result == _pid && WIFEXITED(status) && WEXITSTATUS(status) == 127) {
                spdlog::error("ExternalPreview: could not start {}", _handler.executable);
            } else {
                spdlog::info("ExternalPreview: {} closed", _handler.name);
            }
            _pid = -1;
            finish();
        }
#endif
    }

    void stopChild()
    {
#if defined(__unix__) || defined(__APPLE__)
        if (_pid <= 0) {
            return;
        }
        int status = 0;
        if (::waitpid(_pid, &status, WNOHANG) == 0) {
            ::kill(_pid, SIGTERM);
            for (int attempt = 0; attempt < 50; ++attempt) {
                if (::waitpid(_pid, &status, WNOHANG) == _pid) {
                    _pid = -1;
                    break;
                }
                ::usleep(20000);
            }
            if (_pid > 0) {
                ::kill(_pid, SIGKILL);
                (void)::waitpid(_pid, &status, 0);
            }
        }
        _pid = -1;
#endif
        finish();
    }

    void finish()
    {
        if (_finished) {
            return;
        }
        _finished = true;
        // The other app drew over the whole screen: repaint everything.
        if (lv_screen_active()) {
            lv_obj_invalidate(lv_screen_active());
        }
    }
};

class ExternalPreviewSupport : public PreviewSupport {
public:
    const char* id() const override
    {
        return "external";
    }

    bool supports(const FileEntry& file) const override
    {
        if (!isRegularPreviewFile(file)) {
            return false;
        }
        ExternalHandler handler;
        return findExternalHandler(file.extension, handler);
    }

    std::unique_ptr<PreviewPage> open(const FileEntry& file) const override
    {
        if (!isRegularPreviewFile(file)) {
            return nullptr;
        }
        ExternalHandler handler;
        if (!findExternalHandler(file.extension, handler)) {
            return nullptr;
        }
        return std::make_unique<ExternalPreviewPage>(file, std::move(handler));
    }
};

}  // namespace

std::unique_ptr<PreviewSupport> createExternalPreviewSupport()
{
    return std::make_unique<ExternalPreviewSupport>();
}

std::unique_ptr<PreviewPage> createExternalPreviewPage(const FileEntry& file, ExternalHandler handler)
{
    if (!isRegularPreviewFile(file)) {
        return nullptr;
    }
    return std::make_unique<ExternalPreviewPage>(file, std::move(handler));
}

}  // namespace files
