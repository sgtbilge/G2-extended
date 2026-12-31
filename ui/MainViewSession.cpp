// File, slot-file, Init Patch, and unsaved-changes session handling for MainView (extracted from MainView.cpp, X-44).
#include "MainView.h"

#include "CableLayout.h"
#include "PatchLibraryModel.h"
#include "Skin.h"

#include "g2/edit.hpp"
#include "g2/file.hpp"

#include <algorithm>
#include <vector>

namespace g2ui {
namespace {

const juce::String kOpenPattern = "*.pch2;*.prf2";

} // namespace

juce::File MainView::dialogFolder() const
{
    // The document's folder, else G2fresh/Patches in the Music folder (PatchLibraryModel.h), else Documents.
    const auto music = juce::File::getSpecialLocation(juce::File::userMusicDirectory).getFullPathName().toStdString();
    const juce::File folder{juce::String(g2ui::dialogFolder(doc_.file().getFullPathName().toStdString(), defaultPatchFolder(music)))};
    return folder.isDirectory() ? folder : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
}

void MainView::newTo(int slot)
{
    const auto letter = juce::String::charToString(static_cast<juce::juce_wchar>('A' + slot));
    if (doc_.isPerformance()) {
        // The slot's patch emptied, as one undo step, and focused.
        doc_.setSlot(slot);
        if (doc_.perform("New patch in slot " + letter, [](g2::Patch& p) { p = g2::Patch::makeDefault(); }))
            doc_.setName("No name");
        return;
    }
    if (synth_ == nullptr || !synth_->ready())
        return;
    confirmDiscard([this, slot] {
        doc_.newPatch();
        setZoom(1.0f);
        synth_->sendPatch(slot); // the slot cleared for it
    });
}

void MainView::openTo(int slot)
{
    chooser_ = std::make_unique<juce::FileChooser>("Open a G2 patch into slot " + juce::String::charToString(static_cast<juce::juce_wchar>('A' + slot)),
                                                   dialogFolder(), "*.pch2");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this, slot](const juce::FileChooser& fc) {
                              const auto f = fc.getResult();
                              if (f == juce::File())
                                  return;
                              if (!doc_.isPerformance()) {
                                  if (synth_ == nullptr || !synth_->ready())
                                      return;
                                  confirmDiscard([this, f, slot] {
                                      loadFile(f);
                                      if (!doc_.isPerformance())
                                          synth_->sendPatch(slot);
                                  });
                                  return;
                              }
                              // Into the performance's slot, as one undo step (as Open in Slot).
                              juce::MemoryBlock mb;
                              g2::Patch patch;
                              try {
                                  if (!f.loadFileAsData(mb))
                                      throw std::runtime_error("cannot read the file");
                                  const auto* data = static_cast<const std::uint8_t*>(mb.getData());
                                  auto loaded = g2::load(std::vector<std::uint8_t>(data, data + mb.getSize()), {});
                                  auto* p = std::get_if<g2::Patch>(&loaded.content);
                                  if (p == nullptr)
                                      throw std::runtime_error("not a patch");
                                  patch = std::move(*p);
                              } catch (const std::exception& e) {
                                  setStatus(f.getFileName() + ": " + e.what());
                                  return;
                              }
                              doc_.setSlot(slot);
                              if (doc_.perform("Open in slot " + juce::String::charToString(static_cast<juce::juce_wchar>('A' + slot)),
                                               [&patch](g2::Patch& p) { p = patch; }))
                                  doc_.setName(f.getFileNameWithoutExtension());
                          });
}

void MainView::saveFrom(int slot)
{
    g2::Patch patch;
    juce::String name;
    if (const auto* perf = doc_.performance()) {
        patch = doc_.slotPatch(slot);
        name = PatchDocument::fromG2Bytes(perf->header.slots[static_cast<std::size_t>(slot)].patchName);
    } else if (const auto onSynth = synth_ != nullptr ? synth_->synthSlotPatch(slot) : std::nullopt) {
        patch = onSynth->first;
        name = juce::String(onSynth->second);
    } else {
        return;
    }
    const auto fileName = juce::String(g2::edit::fileNameForPatch(name.toStdString())).trim();
    const auto folder = dialogFolder();
    chooser_ = std::make_unique<juce::FileChooser>("Save the patch in slot " + juce::String::charToString(static_cast<juce::juce_wchar>('A' + slot)),
                                                   folder.getChildFile((fileName.isEmpty() ? juce::String("No name") : fileName) + ".pch2"), "*.pch2");
    chooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this, patch](const juce::FileChooser& fc) {
                              auto f = fc.getResult();
                              if (f == juce::File())
                                  return;
                              f = f.hasFileExtension(".pch2") ? f : f.withFileExtension(".pch2");
                              const auto bytes = g2::savePatch(patch);
                              setStatus(f.replaceWithData(bytes.data(), bytes.size()) ? "Saved " + f.getFileName()
                                                                                       : "Could not write " + f.getFullPathName());
                          });
}

juce::File MainView::initPatchFile(int n)
{
    return userSettings().getFile().getParentDirectory().getChildFile(initPatchFileName(n));
}

void MainView::saveInitPatch(int n)
{
    // CEditorApp::HandleDefaultPatchSave @00149e1c: the top patch (in a performance, the focused slot's), as it is.
    const auto f = initPatchFile(n);
    const auto bytes = g2::savePatch(doc_.patch());
    if (f.getParentDirectory().createDirectory() && f.replaceWithData(bytes.data(), bytes.size()))
        setStatus("Saved \"" + doc_.name() + "\" as Init Patch " + juce::String(n));
    else
        setStatus("Could not write " + f.getFullPathName());
}

void MainView::recallInitPatch(int n)
{
    // CEditorApp::HandleDefaultPatchOpen @0014a5c8: nothing without the file; else, after asking about unsaved
    // changes, the file as a new patch (if connected, into the focused slot). The file stays the template: Save asks
    // where, rather than overwrite it.
    const auto f = initPatchFile(n);
    juce::MemoryBlock mb;
    if (!f.existsAsFile() || !f.loadFileAsData(mb)) {
        setStatus("No Init Patch " + juce::String(n) + " yet: File > Save InitPatch " + juce::String(n) + " makes one");
        return;
    }
    const auto* data = static_cast<const std::uint8_t*>(mb.getData());
    const std::vector<std::uint8_t> bytes(data, data + mb.getSize());
    const auto name = f.getFileNameWithoutExtension(); // a patch file's name is its file name
    if (doc_.isPerformance()) {
        // Into the focused slot, as one undo step (as Open in Slot).
        g2::Patch patch;
        try {
            auto loaded = g2::load(bytes, {});
            auto* p = std::get_if<g2::Patch>(&loaded.content);
            if (p == nullptr)
                throw std::runtime_error("not a patch");
            patch = std::move(*p);
        } catch (const std::exception& e) {
            setStatus(f.getFileName() + ": " + e.what());
            return;
        }
        if (doc_.perform("Init " + juce::String(n), [&patch](g2::Patch& p) { p = patch; })) {
            doc_.setName(name);
            setStatus("Init Patch " + juce::String(n) + " is in slot " + juce::String::charToString(static_cast<juce::juce_wchar>('A' + doc_.slot())));
        }
        return;
    }
    confirmDiscard([this, bytes, name, n] {
        try {
            doc_.loadBytes(bytes);
        } catch (const std::exception& e) {
            setStatus("Init Patch " + juce::String(n) + ": " + e.what());
            return;
        }
        doc_.setFile({});
        doc_.setName(name);
        doc_.markSaved(); // just recalled: nothing to lose
        setStatus("New patch from Init Patch " + juce::String(n));
        updateToolbar();
        setZoom(1.0f); // as Open
    });
}


// ---- File Drag and Drop (X-39) --------------------------------------------------

bool MainView::isInterestedInFileDrag(const juce::StringArray& files)
{
    for (const auto& path : files) {
        const juce::File f(path);
        if (f.hasFileExtension(".pch2;.prf2"))
            return true;
    }
    return false;
}

void MainView::fileDragEnter(const juce::StringArray& files, int, int)
{
    fileDragOver_ = isInterestedInFileDrag(files);
    repaint();
}

void MainView::fileDragExit(const juce::StringArray&)
{
    if (fileDragOver_) {
        fileDragOver_ = false;
        repaint();
    }
}

void MainView::filesDropped(const juce::StringArray& files, int, int)
{
    fileDragOver_ = false;
    repaint();
    for (const auto& path : files) {
        const juce::File f(path);
        if (f.existsAsFile() && f.hasFileExtension(".pch2;.prf2")) {
            confirmDiscard([this, f] { openFile(f); });
            return;
        }
    }
}

// ---- Files ----------------------------------------------------------------------

void MainView::confirmDiscard(std::function<void()> then)
{
    if (!doc_.isDirty()) {
        then();
        return;
    }
    // Save / Discard / Cancel prompt prevents accidental loss of unsaved edits (X-37).
    juce::AlertWindow::showYesNoCancelBox(
        juce::MessageBoxIconType::QuestionIcon, "Unsaved changes",
        "\"" + doc_.name() + "\" has unsaved changes.", "Save", "Discard", "Cancel", this,
        juce::ModalCallbackFunction::create([safe = juce::Component::SafePointer<MainView>(this), onProceed = std::move(then)](int r) mutable {
            if (!safe)
                return;
            if (r == 1)
                safe->save(false, std::move(onProceed));
            else if (r == 2)
                onProceed();
        }));
}

void MainView::discardChanges()
{
    if (!doc_.isDirty())
        return;
    const auto f = doc_.file();
    juce::MemoryBlock mb;
    bool reverted = false;
    if (f.existsAsFile() && f.loadFileAsData(mb)) {
        try {
            const auto* p = static_cast<const std::uint8_t*>(mb.getData());
            doc_.loadBytes(std::vector<std::uint8_t>(p, p + mb.getSize()), true);
            doc_.setFile(f);
            if (const auto layout = cablelayout::fileFor(f); layout.existsAsFile())
                doc_.applyLayoutJson(layout.loadFileAsString());
            reverted = true;
        } catch (const std::exception&) {
        }
    }
    if (!reverted)
        doc_.newPatch();
    doc_.dispatchPendingMessages(); // the saved session state follows now, not after quitting
}

void MainView::newPatch()
{
    confirmDiscard([this] {
        doc_.newPatch();
        setZoom(1.0f); // a new document starts at 100%
    });
}

void MainView::open()
{
    confirmDiscard([this] {
        chooser_ = std::make_unique<juce::FileChooser>("Open a G2 patch or performance", doc_.file() != juce::File() ? doc_.file() : dialogFolder(), kOpenPattern);
        chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this](const juce::FileChooser& fc) {
                                  if (fc.getResult() != juce::File())
                                      openFile(fc.getResult());
                              });
    });
}

void MainView::openFile(const juce::File& f)
{
    loadFile(f);
}

void MainView::loadFile(const juce::File& f, bool ignoreChecksum)
{
    juce::MemoryBlock mb;
    if (!f.loadFileAsData(mb)) {
        setStatus("Cannot read " + f.getFullPathName());
        return;
    }
    try {
        const auto* p = static_cast<const std::uint8_t*>(mb.getData());
        doc_.loadBytes(std::vector<std::uint8_t>(p, p + mb.getSize()), ignoreChecksum);
        doc_.setFile(f);
        // Cable shapes, kept beside the patch (see CableLayout.h).
        if (const auto layout = cablelayout::fileFor(f); layout.existsAsFile())
            doc_.applyLayoutJson(layout.loadFileAsString());
        recent_.addFile(f);
        userSettings().setValue("recentFiles", recent_.toString());
        // The original converts an old file silently (it asks only when it is
        // saved); G2fresh also says so here.
        juce::StringArray notes;
        if (doc_.convertedFrom() != 0)
            notes.add("converted from version " + juce::String(doc_.convertedFrom()));
        if (ignoreChecksum)
            notes.add("checksum ignored");
        setStatus("Opened " + f.getFileName() + (notes.isEmpty() ? juce::String() : " (" + notes.joinIntoString(", ") + ")"));
        updateToolbar();
        setZoom(1.0f); // an opened document starts at 100%
        // The original repairs what it cannot load as it is, and says so.
        if (const auto report = doc_.loadReport(); report.isNotEmpty())
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, f.getFileName(),
                                                   report.substring(0, 1).toUpperCase() + report.substring(1) + ".", {}, this);
    } catch (const g2::ChecksumError&) {
        juce::AlertWindow::showOkCancelBox(
            juce::MessageBoxIconType::WarningIcon, "Checksum error",
            f.getFileName() + "'s checksum is wrong: the file may be damaged, or was written by another "
                              "program. Open it anyway?",
            "Open anyway", "Cancel", this,
            juce::ModalCallbackFunction::create([safe = juce::Component::SafePointer<MainView>(this), f](int r) {
                if (safe && r == 1)
                    safe->loadFile(f, true);
            }));
    } catch (const std::exception& e) {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Cannot open patch",
                                               f.getFileName() + ": " + e.what(), {}, this);
    }
}

juce::String MainView::suggestedFileName() const
{
    // Utils::MakeFileNameFromPatchName: the name with characters a file name
    // can't take as spaces.
    const auto name = juce::String(g2::edit::fileNameForPatch(doc_.name().toStdString())).trim();
    return name.isEmpty() ? juce::String("No name") : name;
}

void MainView::saveTo(const juce::File& f, std::function<void()> afterSave)
{
    // A patch converted from an old version when it was opened: the original
    // asks first, whichever way it is saved (CPatch::SaveToFile @000da3f4 ->
    // CFilePortUtils::ConvertAlert @000308c4, "[WARN][Convert File]File will
    // be converted to new format.[Cancel][OK]"). Cancel saves nothing; OK
    // saves in the current format, and the question is not asked again.
    if (doc_.conversionPending()) {
        juce::AlertWindow::showOkCancelBox(
            juce::MessageBoxIconType::WarningIcon, "Convert File", "File will be converted to new format.", "OK",
            "Cancel", this,
            juce::ModalCallbackFunction::create([safe = juce::Component::SafePointer<MainView>(this), f,
                                                 done = std::move(afterSave)](int r) mutable {
                if (safe == nullptr || r != 1)
                    return;
                safe->doc_.conversionDone();
                safe->writeFile(f, std::move(done));
            }));
        return;
    }
    writeFile(f, std::move(afterSave));
}

void MainView::writeFile(const juce::File& f, std::function<void()> afterSave)
{
    std::vector<std::uint8_t> bytes;
    try {
        bytes = doc_.saveBytes();
    } catch (const std::exception& e) {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Cannot save patch", e.what(), {},
                                               this);
        return;
    }
    if (f.replaceWithData(bytes.data(), bytes.size())) {
        // Cable shapes go to the layout file beside the patch; without
        // bent cables an old layout file is removed.
        const auto layout = cablelayout::fileFor(f);
        if (const auto json = doc_.layoutJson(); json.isNotEmpty())
            layout.replaceWithText(json);
        else if (layout.existsAsFile())
            layout.deleteFile();
        const auto name = doc_.name();
        doc_.setFile(f);
        if (doc_.isPerformance())
            doc_.setName(name);
        doc_.conversionDone(); // the file is in the current format now
        doc_.markSaved();
        recent_.addFile(f);
        userSettings().setValue("recentFiles", recent_.toString());
        setStatus("Saved " + f.getFileName());
        if (afterSave)
            afterSave();
    } else {
        setStatus("Cannot write " + f.getFullPathName());
    }
}

void MainView::save(bool saveAs, std::function<void()> afterSave)
{
    // A patch saved under a new name goes to a new file.
    const bool renamed = !doc_.isPerformance() && doc_.file() != juce::File()
                         && doc_.file().getFileNameWithoutExtension() != doc_.name();
    if (!saveAs && !renamed && doc_.file() != juce::File()) {
        saveTo(doc_.file(), std::move(afterSave));
        return;
    }
    const auto ext = doc_.fileExtension();
    const auto folder = dialogFolder();
    const auto suggested = doc_.isPerformance() && doc_.file() != juce::File()
                               ? doc_.file()
                               : folder.getChildFile(suggestedFileName() + ext);
    chooser_ = std::make_unique<juce::FileChooser>(doc_.isPerformance() ? "Save the G2 performance" : "Save the G2 patch",
                                                   suggested, "*" + ext);
    chooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this, ext, done = std::move(afterSave)](const juce::FileChooser& fc) mutable {
                              auto f = fc.getResult();
                              if (f == juce::File())
                                  return;
                              saveTo(f.hasFileExtension(ext) ? f : f.withFileExtension(ext), std::move(done));
                          });
}

void MainView::saveSelection()
{
    auto* area = areaWithSelection();
    if (!area)
        return;
    const auto part = g2::edit::selectionPatch(doc_.patch(), area->location(), area->selection());
    const auto folder = dialogFolder();
    chooser_ = std::make_unique<juce::FileChooser>("Save the selection as a G2 patch", folder.getChildFile("Selection.pch2"),
                                                   "*.pch2");
    chooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this, part](const juce::FileChooser& fc) {
                              auto f = fc.getResult();
                              if (f == juce::File())
                                  return;
                              f = f.hasFileExtension(".pch2") ? f : f.withFileExtension(".pch2");
                              const auto bytes = g2::savePatch(part);
                              if (f.replaceWithData(bytes.data(), bytes.size()))
                                  setStatus("Saved " + juce::String(part.va.modules.size() + part.fx.modules.size())
                                            + " modules to " + f.getFileName());
                              else
                                  setStatus("Could not write " + f.getFullPathName());
                          });
}

void MainView::insertPatchFile()
{
    chooser_ = std::make_unique<juce::FileChooser>("Insert the modules of a G2 patch", dialogFolder(), "*.pch2");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this](const juce::FileChooser& fc) {
                              const auto f = fc.getResult();
                              if (f == juce::File())
                                  return;
                              juce::MemoryBlock mb;
                              if (!f.loadFileAsData(mb)) {
                                  setStatus("Could not read " + f.getFullPathName());
                                  return;
                              }
                              g2::Patch file;
                              try {
                                  const auto* data = static_cast<const std::uint8_t*>(mb.getData());
                                  auto loaded = g2::load(std::span<const std::uint8_t>(data, mb.getSize()));
                                  if (loaded.isPerformance()) {
                                      setStatus("A performance's modules cannot be inserted: open one of its patches");
                                      return;
                                  }
                                  file = std::get<g2::Patch>(std::move(loaded.content));
                              } catch (const std::exception& e) {
                                  setStatus(f.getFileName() + ": " + e.what());
                                  return;
                              }
                              juce::String error;
                              if (doc_.perform("Insert " + f.getFileNameWithoutExtension(),
                                               [&](g2::Patch& p) { g2::edit::insertPatch(p, file); }, &error))
                                  setStatus("Inserted the modules of " + f.getFileName());
                              else
                                  setStatus("Cannot insert " + f.getFileName() + ": " + error);
                          });
}

} // namespace g2ui
