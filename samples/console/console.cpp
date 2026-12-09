/* SPDX-License-Identifier: MIT
 * Demonstrates registering a console command. */

#include <openloader/oop/openloader.hpp>

#include <cstring>

static openloader::ScopedCommand s_cmd;

class ConsolePlugin : public openloader::PluginBase {
public:
    static const ol_plugin_manifest* manifest() {
        static const ol_plugin_manifest m{
            .structSize = OL_PLUGIN_MANIFEST_V1_SIZE,
            .apiVersion = OL_API_VERSION,
            .id = "sample.console",
            .name = "Console Sample",
            .version = "1.0.0",
            .flags = 0,
            .priority = 0,
            .requiredCaps = 0,
            .dependencies = nullptr,
            .dependencyCount = 0,
            .reserved = 0,
        };
        return &m;
    }

    ol_result onLoad(openloader::Core& core) override {
        ol_command_desc desc{};
        desc.structSize = OL_COMMAND_DESC_V1_SIZE;
        desc.thread = OL_THREAD_ANY;
        desc.name = "sample.greet";
        desc.help = "Prints a greeting to the console output.";
        desc.handler = &greetHandler;
        desc.userData = nullptr;

        auto cmd = core.registerCommand(&desc);
        if (!cmd) return cmd.raw();
        s_cmd = std::move(cmd.value());
        core.log(OL_LOG_INFO, "Console command 'sample.greet' registered");
        return OL_OK;
    }

    void onUnload() override { s_cmd.reset(); }

private:
    static ol_result OL_CALL greetHandler(
            const char* args, const ol_console_output* out, void*) noexcept {
        if (args && args[0]) {
            out->write(out->sink, "Hello, ");
            out->write(out->sink, args);
            out->write(out->sink, "!\n");
        } else {
            out->write(out->sink, "Hello, World!\n");
        }
        return OL_OK;
    }
};

OL_DEFINE_PLUGIN(ConsolePlugin)
