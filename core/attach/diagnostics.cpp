#include <openloader/host/diagnostics.h>

#include <openloader_boot/stats.hpp>

extern "C" {

OL_HOST_API int32_t OL_CALL ol_host_get_stats(ol_host_stats* outStats) noexcept {
    if (outStats == nullptr) {
        return OL_ERR_INVALID_ARG;
    }
    if (outStats->structSize < OL_HOST_STATS_V1_SIZE) {
        return OL_ERR_BAD_STRUCT_SIZE;
    }
    const openloader::boot::SessionStats& stats = openloader::boot::sessionStats();
    ol_host_stats values{};
    values.attached = stats.attached.load();
    values.manifestVerified = stats.manifestVerified.load();
    values.sitesChecked = stats.sitesChecked.load();
    values.sitesMatched = stats.sitesMatched.load();
    values.hooksInstalled = stats.hooksInstalled.load();
    values.hookHitCount = stats.hookHits.load();
    values.frameCount = stats.frames.load();
    values.uiFrameCount = stats.uiFrames.load();
    values.gameCreateCount = stats.gameCreates.load();
    values.gameDestroyCount = stats.gameDestroys.load();
    values.shutdownCount = stats.shutdowns.load();
    values.postedTasks = stats.postedTasks.load();
    values.vfsProbes = stats.vfsReads.load();

    // Only whole fields inside the caller's structSize are written; the tail stays untouched.
    const uint32_t hostSize = outStats->structSize;
#define OL_STAT_FIELD(field)                                                          \
    if (OL_STRUCT_HAS_FIELD(outStats, ol_host_stats, field)) {                         \
        outStats->field = values.field;                                               \
    }
    OL_STAT_FIELD(attached)
    OL_STAT_FIELD(manifestVerified)
    OL_STAT_FIELD(sitesChecked)
    OL_STAT_FIELD(sitesMatched)
    OL_STAT_FIELD(hooksInstalled)
    OL_STAT_FIELD(hookHitCount)
    OL_STAT_FIELD(frameCount)
    OL_STAT_FIELD(uiFrameCount)
    OL_STAT_FIELD(gameCreateCount)
    OL_STAT_FIELD(gameDestroyCount)
    OL_STAT_FIELD(shutdownCount)
    OL_STAT_FIELD(postedTasks)
    OL_STAT_FIELD(vfsProbes)
#undef OL_STAT_FIELD
    outStats->structSize = hostSize;
    return OL_OK;
}

}
