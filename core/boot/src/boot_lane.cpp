#include <openloader_boot/attach_plan.hpp>
#include <openloader_boot/boot_lane.hpp>
#include <openloader_boot/fs_utf8.hpp>
#include <openloader_boot/log_lines.hpp>
#include <openloader_boot/stats.hpp>

#include <utility>

#ifndef OPENLOADER_CORE_VERSION
#define OPENLOADER_CORE_VERSION "0.0.0"
#endif

namespace openloader::boot {

namespace {

void OL_CALL countPostedTask(void* context) noexcept {
    static_cast<std::atomic<uint32_t>*>(context)->fetch_add(1, std::memory_order_relaxed);
}

const char* manifestStateName(internal::ManifestState state) noexcept {
    switch (state) {
        case internal::ManifestState::Verified: return "verified";
        case internal::ManifestState::Refused: return "refused";
        case internal::ManifestState::NotLoaded: return "none";
    }
    return "none";
}

} // namespace

// Diagnostic probes ([diagnostics] probes): the first frame posts a counting task to the host's game
// thread and the first game create reads the host's probe file, so a host test sees both services work.
class BootLane::ProbeSink final : public internal::LifecycleSink {
public:
    explicit ProbeSink(HostServicesImpl& services) noexcept : services_(services) {}

    void onFrame(uint64_t) noexcept override {
        if (!posted_.exchange(true)) {
            (void)services_.postToGameThread(&countPostedTask, &sessionStats().postedTasks);
        }
    }
    void onGameCreate(uint32_t) noexcept override {
        if (!read_.exchange(true)) {
            char buffer[64]{};
            size_t bytesRead = 0;
            (void)services_.vfsRead("virtual/probe.txt", buffer, sizeof(buffer), &bytesRead);
        }
    }

private:
    HostServicesImpl& services_;
    std::atomic<bool> posted_{false};
    std::atomic<bool> read_{false};
};

BootLane::BootLane(const internal::AttachSnapshot& snapshot, const ol_host_services& hostServices)
    : snapshot_(snapshot), services_(snapshot, hostServices) {}

BootLane::~BootLane() = default;

int32_t BootLane::stage1() noexcept {
    try {
        const ConfigReport report = loadSettings(snapshot_.configPath, settings_);
        applyEnvironment(settings_);
        services_.setMinLogLevel(settings_.minLogLevel);

        lines::Line boot(lines::kBoot);
        boot.kv("stage", 1u).kv("core", OPENLOADER_CORE_VERSION).kv("iface", snapshot_.interfaceVersion).kv("image", snapshot_.imageKey);
        boot.kv("info_size", snapshot_.hostInfoSize).kv("services_size", snapshot_.hostServicesSize);
        boot.flag("log", services_.hasLogSink()).flag("post", services_.hasPostToGameThread()).flag("vfs", services_.hasVfsRead());
        services_.log(OL_LOG_INFO, lines::kSubsystemBoot, boot.c_str());

        lines::Line config(lines::kConfig);
        config.kv("status", configStatusName(report.status)).kv("path", snapshot_.configPath.empty() ? "none" : snapshot_.configPath);
        config.kv("log_level", logLevelName(settings_.minLogLevel));
        services_.log(report.status == ConfigStatus::Error ? OL_LOG_ERROR : OL_LOG_INFO, lines::kSubsystemBoot, config.c_str());
        for (const std::string& problem : report.problems) {
            const lines::Line line = std::move(lines::Line(lines::kConfigProblem).kv("detail", problem));
            services_.log(OL_LOG_ERROR, lines::kSubsystemBoot, line.c_str());
        }

        if (settings_.noDialogs) {
            lines::Line line(lines::kNoDialogs);
            line.kv("state", "on").kv("source", settings_.noDialogsSource == NoDialogsSource::Environment ? "env" : "config");
            line.kv("sites", static_cast<uint64_t>(settings_.dialogSites.size()));
            services_.log(OL_LOG_INFO, lines::kSubsystemBoot, line.c_str());
        }
        return OL_OK;
    } catch (...) {
        services_.log(OL_LOG_ERROR, lines::kSubsystemBoot, "OL-BOOT stage=1 status=exception");
        return OL_ERR_INTERNAL;
    }
}

bool BootLane::link(internal::Registry& registry) noexcept {
    registry_ = &registry;
    manifest_ = registry.findAs<internal::ManifestStore>();
    hookService_ = registry.findAs<internal::HookService>();
    hub_ = registry.findAs<internal::LifecycleHub>();
    if (manifest_ == nullptr || hookService_ == nullptr || hub_ == nullptr) {
        return false;
    }
    if (settings_.probes) {
        try {
            probes_ = std::make_unique<ProbeSink>(services_);
        } catch (...) {
            return false;
        }
        if (!hub_->addSink(*probes_)) {
            probes_.reset();
            return false;
        }
    }
    return true;
}

void BootLane::unlink() noexcept {
    if (probes_ != nullptr && hub_ != nullptr) {
        hub_->removeSink(*probes_);
    }
    probes_.reset();
    manifest_ = nullptr;
    hookService_ = nullptr;
    hub_ = nullptr;
    registry_ = nullptr;
}

void BootLane::afterManifestLoad(internal::ManifestState state) noexcept {
    try {
        SessionStats& stats = sessionStats();
        const bool verified = state == internal::ManifestState::Verified;
        const uint32_t sites = verified && manifest_ != nullptr ? static_cast<uint32_t>(manifest_->siteCount()) : 0u;
        stats.manifestVerified.store(verified ? 1u : 0u);
        stats.sitesChecked.store(sites);
        stats.sitesMatched.store(sites);
        lines::Line line(lines::kManifest);
        line.kv("state", manifestStateName(state)).kv("sites", sites);
        if (!verified) {
            line.kv("hooks", 0u);
        }
        services_.log(verified ? OL_LOG_INFO : OL_LOG_ERROR, lines::kSubsystemBoot, line.c_str());
    } catch (...) {
    }
}

void BootLane::installAttachHooks() noexcept {
    try {
        if (manifest_ == nullptr || hookService_ == nullptr || manifest_->state() != internal::ManifestState::Verified) {
            return;
        }
        if (attachStepIsQuiet(settings_)) {
            return;
        }
        if (!settings_.enableHooks) {
            const lines::Line line = std::move(lines::Line(lines::kHooksDisabled).kv("source", "config"));
            services_.log(OL_LOG_WARN, lines::kSubsystemBoot, line.c_str());
            return;
        }
        if (!hookService_->attachPhaseOpen()) {
            const lines::Line line = std::move(lines::Line(lines::kAttachHookFailed).kv("site", "all").kv("status", "attach-phase-closed"));
            services_.log(OL_LOG_ERROR, lines::kSubsystemBoot, line.c_str());
            return;
        }
        if (wantsAttachHooks(settings_)) {
            (void)hooks_.install(*hookService_, services_, settings_);
        }
        // Install safety guards [LH-09..11, SP-03]
        if (settings_.guardSettings.enable && wantsGuards(settings_)) {
            const auto counts = guards_.install(*hookService_, services_, effectiveGuardSettings(settings_));
            const lines::Line line = std::move(lines::Line(lines::kGuardsSummary)
                .kv("installed", counts.installed).kv("failed", counts.failed));
            services_.log(OL_LOG_INFO, lines::kSubsystemBoot, line.c_str());
        } else if (wantsGuards(settings_)) {
            const lines::Line line = std::move(lines::Line(lines::kGuardsDisabled).kv("source", "config"));
            services_.log(OL_LOG_INFO, lines::kSubsystemBoot, line.c_str());
        }
    } catch (...) {
    }
}

void BootLane::signalReady(size_t plugins) noexcept {
    if (ready_.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    try {
        const internal::ManifestState state = manifest_ != nullptr ? manifest_->state() : internal::ManifestState::NotLoaded;
        lines::Line line(lines::kReady);
        line.kv("core", OPENLOADER_CORE_VERSION).kv("iface", snapshot_.interfaceVersion).kv("image", snapshot_.imageKey);
        line.kv("manifest", manifestStateName(state)).kv("hooks", hooks_.installed()).kv("plugins", static_cast<uint64_t>(plugins));
        line.flag("no_dialogs", settings_.noDialogs).kv("dialog_hooks", hooks_.installedDialogs());
        if (guards_.installed() > 0) line.kv("guards", guards_.installed());
        services_.log(OL_LOG_INFO, lines::kSubsystemBoot, line.c_str());

        if (!settings_.readyFile.empty()) {
            const std::string content = line.str() + "\n";
            readyFileWritten_ = writeFileUtf8(settings_.readyFile, content);
            const lines::Line fileLine = std::move(lines::Line(lines::kReadyFile).kv("status", readyFileWritten_ ? "written" : "failed").kv("path", settings_.readyFile));
            services_.log(readyFileWritten_ ? OL_LOG_INFO : OL_LOG_WARN, lines::kSubsystemBoot, fileLine.c_str());
        }
    } catch (...) {
        services_.log(OL_LOG_ERROR, lines::kSubsystemBoot, "OL-READY status=exception");
    }
}

void BootLane::removeAttachHooks() noexcept {
    if (hookService_ != nullptr) {
        guards_.remove(*hookService_, services_);
        hooks_.remove(*hookService_, services_);
    }
}

void BootLane::logDetached(uint32_t hooksRemoved) noexcept {
    try {
        const lines::Line line = std::move(lines::Line(lines::kDetached).kv("hooks_removed", hooksRemoved));
        services_.log(OL_LOG_INFO, lines::kSubsystemBoot, line.c_str());
    } catch (...) {
    }
}

void BootLane::removeReadyFile() noexcept {
    if (readyFileWritten_) {
        removeFileUtf8(settings_.readyFile);
        readyFileWritten_ = false;
    }
}

} // namespace openloader::boot
