// Pure project-state codec shared by G2EditorProcessor and headless tests (X-41, X-42).
// Caches the base64 representation of the gzipped emulated G2 flash blob so document
// edits and wheel movements do not re-encode up to 8 MB of flash on every change.
#pragma once

#include <juce_data_structures/juce_data_structures.h>

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace g2io {

struct ProjectState {
    static constexpr int kCurrentVersion = 1;

    int version = kCurrentVersion;
    juce::String name;
    juce::String file;
    bool edited = false;
    int convertedFrom = 0;
    std::vector<std::uint8_t> patchBytes;
    juce::String layout;
    juce::String midiOut;
    juce::String midiOutName;
    int midiChannel = 0;
    bool emulated = true;
    bool hostClock = false;
    double masterLevel = 1.0;
    bool mixOut34 = false;
    bool micInput = false;
    double micLevel = 0.5;
    double modWheel = 0.5;
    double globalWheel1 = 0.5;
    double globalWheel2 = 0.5;

    struct DecodeResult {
        bool legacyRawPatch = false;
        bool hasPatchBytes = false;
        juce::StringArray problems;
    };

    const juce::MemoryBlock& flashGz() const { return flashGz_; }
    const juce::String& flashGzBase64() const { return flashGzBase64_; }
    std::uint64_t flashBase64Rebuilds() const { return flashBase64Rebuilds_; }

    void clearFlashGz()
    {
        flashGz_.reset();
        flashGzBase64_.clear();
    }

    // Updates flashGz_ and recomputes its base64 cache ONLY when the bytes actually changed.
    void setFlashGz(juce::MemoryBlock gz)
    {
        if (gz == flashGz_)
            return;
        flashGz_ = std::move(gz);
        flashGzBase64_ = flashGz_.getSize() > 0 ? flashGz_.toBase64Encoding() : juce::String{};
        ++flashBase64Rebuilds_;
    }

    // Stores both the gzipped flash and its precomputed base64 (from decode or a background worker),
    // avoiding any base64 work on the message thread.
    void setFlashGzWithBase64(juce::MemoryBlock gz, juce::String base64)
    {
        flashGz_ = std::move(gz);
        flashGzBase64_ = std::move(base64);
    }

    std::vector<std::uint8_t> encode() const
    {
        juce::ValueTree state("G2fresh");
        juce::MemoryBlock data(patchBytes.data(), patchBytes.size());
        state.setProperty("version", version, nullptr);
        state.setProperty("name", name, nullptr);
        state.setProperty("file", file, nullptr);
        state.setProperty("edited", edited, nullptr);
        state.setProperty("convertedFrom", convertedFrom, nullptr);
        state.setProperty("data", data.toBase64Encoding(), nullptr);
        state.setProperty("layout", layout, nullptr);
        state.setProperty("midiOut", midiOut, nullptr);
        state.setProperty("midiOutName", midiOutName, nullptr);
        state.setProperty("midiChannel", midiChannel, nullptr);
        state.setProperty("emulated", emulated, nullptr);
        state.setProperty("hostClock", hostClock, nullptr);
        state.setProperty("masterLevel", masterLevel, nullptr);
        state.setProperty("mixOut34", mixOut34, nullptr);
        state.setProperty("micInput", micInput, nullptr);
        state.setProperty("micLevel", micLevel, nullptr);
        state.setProperty("modWheel", modWheel, nullptr);
        state.setProperty("globalWheel1", globalWheel1, nullptr);
        state.setProperty("globalWheel2", globalWheel2, nullptr);
        if (flashGzBase64_.isNotEmpty())
            state.setProperty("emulatorFlash", flashGzBase64_, nullptr);
        juce::MemoryOutputStream out;
        state.writeToStream(out);
        const auto* p = static_cast<const std::uint8_t*>(out.getData());
        return {p, p + out.getDataSize()};
    }

    // Decodes a serialized state blob into *this. Any missing wheel fields keep their current
    // values (acting as defaults). Field-level errors are collected independently (X-13).
    DecodeResult decode(std::span<const std::uint8_t> bytes)
    {
        DecodeResult r;
        patchBytes.clear();
        if (bytes.empty())
            return r;

        const auto state = juce::ValueTree::readFromData(bytes.data(), bytes.size());
        if (!state.hasType("G2fresh")) {
            r.legacyRawPatch = true;
            r.hasPatchBytes = true;
            patchBytes.assign(bytes.begin(), bytes.end());
            return r;
        }

        version = static_cast<int>(state.getProperty("version", kCurrentVersion));
        if (version > kCurrentVersion)
            r.problems.add("Project state was saved by a newer version (state v" + juce::String(version) + ").");

        juce::MemoryBlock data;
        if (data.fromBase64Encoding(state["data"].toString()) && data.getSize() > 0) {
            const auto* p = static_cast<const std::uint8_t*>(data.getData());
            patchBytes.assign(p, p + data.getSize());
            r.hasPatchBytes = true;
        } else {
            r.problems.add("Could not restore saved patch: missing or malformed patch data");
        }

        name = state["name"].toString();
        file = state["file"].toString();
        edited = static_cast<bool>(state.getProperty("edited", false));
        convertedFrom = static_cast<int>(state.getProperty("convertedFrom", 0));
        layout = state["layout"].toString();
        midiOut = state["midiOut"].toString();
        midiOutName = state["midiOutName"].toString();
        midiChannel = static_cast<int>(state.getProperty("midiChannel", 0));
        emulated = static_cast<bool>(state.getProperty("emulated", true));
        hostClock = static_cast<bool>(state.getProperty("hostClock", false));
        masterLevel = std::clamp(static_cast<double>(state.getProperty("masterLevel", 1.0)), 0.0, 1.0);
        mixOut34 = static_cast<bool>(state.getProperty("mixOut34", false));
        micLevel = std::clamp(static_cast<double>(state.getProperty("micLevel", 0.5)), 0.0, 1.0);
        micInput = static_cast<bool>(state.getProperty("micInput", false));
        modWheel = std::clamp(static_cast<double>(state.getProperty("modWheel", modWheel)), 0.0, 1.0);
        globalWheel1 = std::clamp(static_cast<double>(state.getProperty("globalWheel1", globalWheel1)), 0.0, 1.0);
        globalWheel2 = std::clamp(static_cast<double>(state.getProperty("globalWheel2", globalWheel2)), 0.0, 1.0);

        clearFlashGz();
        const juce::String flashText = state["emulatorFlash"].toString();
        if (flashText.isNotEmpty()) {
            juce::MemoryBlock decoded;
            if (decoded.fromBase64Encoding(flashText))
                setFlashGzWithBase64(std::move(decoded), flashText);
            else
                r.problems.add("Could not decode saved Emulated G2 flash memory.");
        }
        return r;
    }

private:
    juce::MemoryBlock flashGz_;
    juce::String flashGzBase64_;
    std::uint64_t flashBase64Rebuilds_ = 0;
};

} // namespace g2io
