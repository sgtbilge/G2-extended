#include "PatchLibraryInternal.h"

namespace g2ui::library_ui {

LibraryScanner::LibraryScanner(juce::File cacheFile)
    : juce::Thread("G2-extended patch library"), cacheFile_(std::move(cacheFile))
{
}

LibraryScanner::~LibraryScanner()
{
    stopThread(20000);
}

void LibraryScanner::start(std::vector<std::filesystem::path> folders)
{
    stopThread(20000);
    {
        const juce::ScopedLock lock(lock_);
        pending_ = {};
    }
    folders_ = std::move(folders);
    startThread(juce::Thread::Priority::low);
}

LibraryScanner::Update LibraryScanner::take()
{
    const juce::ScopedLock lock(lock_);
    Update out = std::move(pending_);
    pending_ = {};
    return out;
}

void LibraryScanner::run()
{
    const auto startTime = juce::Time::getMillisecondCounterHiRes();
    if (!cacheLoaded_) {
        cache_.load(toPath(cacheFile_));
        cacheLoaded_ = true;
    }
    const auto stats = g2::library::scan(folders_, cache_, *this);
    if (cache_.dirty() && cacheFile_ != juce::File())
        cache_.save(toPath(cacheFile_));
    const juce::ScopedLock lock(lock_);
    pending_.finished = !stats.cancelled;
    pending_.stats = stats;
    pending_.milliseconds = juce::Time::getMillisecondCounterHiRes() - startTime;
}

void LibraryScanner::found(std::vector<Entry> entries)
{
    const juce::ScopedLock lock(lock_);
    for (auto& e : entries)
        pending_.found.push_back(std::move(e));
}

void LibraryScanner::removed(std::vector<std::string> paths)
{
    const juce::ScopedLock lock(lock_);
    for (auto& p : paths)
        pending_.removed.push_back(std::move(p));
}

} // namespace g2ui::library_ui
