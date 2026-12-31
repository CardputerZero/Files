#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <utility>

namespace files {

struct VolumeNotice {
    std::string text;
    uint64_t connectedMountId = 0;
};

constexpr size_t kMaxQueuedVolumeNotices = 4;

inline bool sameVolumeNotice(const VolumeNotice& left, const VolumeNotice& right)
{
    return left.text == right.text && left.connectedMountId == right.connectedMountId;
}

inline void enqueueVolumeNotice(std::deque<VolumeNotice>& queue, const VolumeNotice& current, VolumeNotice notice)
{
    if (notice.text.empty() || sameVolumeNotice(current, notice)) {
        return;
    }
    for (const auto& queued : queue) {
        if (sameVolumeNotice(queued, notice)) {
            return;
        }
    }
    if (queue.size() >= kMaxQueuedVolumeNotices) {
        queue.pop_front();
    }
    queue.push_back(std::move(notice));
}

}  // namespace files
