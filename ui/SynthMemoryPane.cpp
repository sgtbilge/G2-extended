#include "PatchLibraryInternal.h"
#include "Skin.h"

#include "g2/edit.hpp"
#include "g2/firmware.hpp"

#include <algorithm>

namespace g2ui::library_ui {

namespace {

const char* const kLastBankImportFolderKey = "lastBankImportFolder";
const char* const kLastBankExportFolderKey = "lastBankExportFolder";

juce::File rememberedBankFolder(const char* primaryKey, const char* fallbackKey)
{
    for (const char* key : {primaryKey, fallbackKey}) {
        const auto saved = g2ui::userSettings().getValue(key).trim();
        if (saved.isEmpty())
            continue;
        const juce::File f(saved);
        if (f.isDirectory())
            return f;
        if (f.getParentDirectory().isDirectory() && f.getParentDirectory() != f)
            return f.getParentDirectory();
    }
    return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
}

void saveRememberedBankFolder(const char* key, const juce::File& folder)
{
    if (!folder.isDirectory())
        return;
    g2ui::userSettings().setValue(key, folder.getFullPathName());
    g2ui::userSettings().saveIfNeeded();
}

} // namespace

void SynthMemoryPane::ListRows::paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool isSelected)
{
    if (isSelected)
        g.fillAll(kSelection);
    else if (row % 2 != 0)
        g.fillAll(juce::Colour(0xff222428));
    g.setColour(dim && dim(row) && !isSelected ? kFaintText : juce::Colours::white);
    g.setFont(theme::font());
    g.drawText(text ? text(row) : juce::String(), 8, 0, width - 12, height, juce::Justification::centredLeft, true);
}

SynthMemoryPane::SynthMemoryPane(SynthSync& synth, std::function<void(std::function<void()>)> confirmDiscard)
    : synth_(synth), confirmDiscard_(std::move(confirmDiscard))
{
    setTitle("Synth Flash Memory");
    bankRows_.count = [this] { return bankCount(); };
    bankRows_.text = [this](int b) {
        const int n = static_cast<int>(names_[b].size());
        return "Bank " + juce::String(b + 1) + (n > 0 ? "   (" + juce::String(n) + ")" : juce::String());
    };
    bankRows_.dim = [this](int b) { return names_[b].empty(); };
    bankRows_.selected = [this](int b) {
        bank_ = b;
        rebuildVisiblePrograms();
        updateButtons();
    };
    banks_.setModel(&bankRows_);

    progRows_.count = [this] { return static_cast<int>(visibleProgs_.size()); };
    progRows_.text = [this](int row) {
        if (!juce::isPositiveAndBelow(row, static_cast<int>(visibleProgs_.size())))
            return juce::String();
        const int p = visibleProgs_[static_cast<std::size_t>(row)];
        const auto it = names_[bank_].find(p);
        const auto num = juce::String(p + 1).paddedLeft('0', 3);
        if (it == names_[bank_].end())
            return num + "   -";
        return num + "   " + it->second.first
             + (type_ == 0 ? "   [" + juce::String(g2::edit::categoryName(it->second.second)) + "]" : juce::String());
    };
    progRows_.dim = [this](int row) {
        if (!juce::isPositiveAndBelow(row, static_cast<int>(visibleProgs_.size())))
            return true;
        return !names_[bank_].count(visibleProgs_[static_cast<std::size_t>(row)]);
    };
    progRows_.selected = [this](int) { updateButtons(); };
    progRows_.doubleClicked = [this](int) { loadSelected(); };
    progRows_.rightClicked = [this](int row) { showProgramMenu(row); };
    programs_.setModel(&progRows_);

    for (auto* l : {&banks_, &programs_}) {
        l->setColour(juce::ListBox::backgroundColourId, kListBackground);
        l->setRowHeight(22);
        addAndMakeVisible(*l);
    }

    sortSeg_.setTooltip("Sort programs in the selected bank by number, name, or category");
    sortSeg_.onChange = [this](int mode) {
        sortMode_ = mode;
        rebuildVisiblePrograms();
    };
    addAndMakeVisible(sortSeg_);

    importBank_.setTooltip("Import a folder of .pch2/.prf2 files (or a .pchList bank file) into the selected synth bank");
    importBank_.onClick = [this] { startBankImport(); };
    exportBank_.setTooltip("Export every occupied entry in the selected synth bank to a folder (+ .pchList)");
    exportBank_.onClick = [this] { startBankExport(); };
    deleteBank_.setTooltip("Delete all entries in the selected synth bank (requires Memory Protect off)");
    deleteBank_.onClick = [this] { confirmDeleteBank(); };
    for (auto* b : {&importBank_, &exportBank_, &deleteBank_})
        addAndMakeVisible(*b);

    status_.setFont(theme::font());
    status_.setColour(juce::Label::textColourId, kDimText);
    addAndMakeVisible(status_);

    cancelTransfer_.onClick = [this] { cancelTransfer("Transfer cancelled"); };
    addChildComponent(cancelTransfer_);

    slotLabel_.setFont(theme::font());
    slotLabel_.setColour(juce::Label::textColourId, kDimText);
    slotLabel_.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(slotLabel_);

    slotSeg_.setTooltip("Target slot on the synth for Load / Store");
    slotSeg_.setSelected(synth_.boundSlot() >= 0 ? synth_.boundSlot() : 0);
    slotSeg_.onChange = [this](int) { updateButtons(); };
    addAndMakeVisible(slotSeg_);

    openInEditor_.setToggleState(true, juce::dontSendNotification);
    openInEditor_.setTooltip("Also open the loaded patch/performance in the editor window");
    addAndMakeVisible(openInEditor_);

    loadBtn_.onClick = [this] { loadSelected(); };
    storeBtn_.onClick = [this] { storeSelected(); };
    deleteBtn_.onClick = [this] { deleteSelected(); };
    for (auto* b : {&loadBtn_, &storeBtn_, &deleteBtn_})
        addAndMakeVisible(*b);

    synth_.addChangeListener(this);
    refresh();
}

SynthMemoryPane::~SynthMemoryPane()
{
    cancelTransfer({});
    synth_.removeChangeListener(this);
}

void SynthMemoryPane::setType(int type)
{
    if (type_ == type)
        return;
    type_ = juce::jlimit(0, 1, type);
    bank_ = 0;
    refresh();
    banks_.selectRow(0);
}

void SynthMemoryPane::setFilter(const juce::String& filter)
{
    if (filter_ == filter)
        return;
    filter_ = filter;
    rebuildVisiblePrograms();
    updateButtons();
}

int SynthMemoryPane::selectedProgram() const
{
    const int row = programs_.getSelectedRow();
    return juce::isPositiveAndBelow(row, static_cast<int>(visibleProgs_.size()))
        ? visibleProgs_[static_cast<std::size_t>(row)]
        : -1;
}

void SynthMemoryPane::resized()
{
    auto r = getLocalBounds();
    auto bottom = r.removeFromBottom(28);
    deleteBtn_.setBounds(bottom.removeFromRight(68));
    bottom.removeFromRight(6);
    storeBtn_.setBounds(bottom.removeFromRight(138));
    bottom.removeFromRight(6);
    loadBtn_.setBounds(bottom.removeFromRight(72));
    bottom.removeFromRight(10);
    if (type_ == 0) {
        slotSeg_.setBounds(bottom.removeFromRight(112));
        bottom.removeFromRight(4);
        slotLabel_.setBounds(bottom.removeFromRight(36));
        bottom.removeFromRight(8);
    }
    openInEditor_.setBounds(bottom.removeFromRight(126));
    bottom.removeFromRight(8);
    if (cancelTransfer_.isVisible()) {
        cancelTransfer_.setBounds(bottom.removeFromRight(74));
        bottom.removeFromRight(8);
    }
    status_.setBounds(bottom);
    r.removeFromBottom(8);

    const int sidebarW = juce::jlimit(188, 224, getWidth() * 17 / 100);
    auto left = r.removeFromLeft(sidebarW);
    r.removeFromLeft(8);

    deleteBank_.setBounds(left.removeFromBottom(26));
    left.removeFromBottom(5);
    exportBank_.setBounds(left.removeFromBottom(26));
    left.removeFromBottom(5);
    importBank_.setBounds(left.removeFromBottom(26));
    left.removeFromBottom(8);
    sortSeg_.setBounds(left.removeFromBottom(24));
    left.removeFromBottom(8);
    banks_.setBounds(left);
    programs_.setBounds(r);
}

void SynthMemoryPane::refresh()
{
    names_.clear();
    if (const auto* link = synth_.link(); link != nullptr && synth_.ready())
        for (const auto& n : link->state().flash[static_cast<std::size_t>(type_)])
            names_[n.bank][n.prog] = {juce::String(n.name), n.category};
    for (int b = 0; b < bankCount(); ++b)
        names_[b];
    if (!transferring()) {
        const auto msg = synth_.ready()
            ? synth_.statusText() + "   |   " + juce::String(static_cast<int>(names_[bank_].size()))
                  + " / 128 in Bank " + juce::String(bank_ + 1)
            : juce::String("Connect to a G2 or start Emulated G2 (Synth menu) to browse its flash memory");
        status_.setText(msg, juce::dontSendNotification);
        status_.setTooltip(msg);
    }
    banks_.updateContent();
    banks_.repaint();
    if (banks_.getSelectedRow() < 0 && synth_.ready())
        banks_.selectRow(0);
    rebuildVisiblePrograms();
    updateButtons();
}

int SynthMemoryPane::bankCount() const
{
    return (std::max)(type_ == 0 ? kPatchBanks : kPerfBanks, names_.empty() ? 0 : names_.rbegin()->first + 1);
}

void SynthMemoryPane::rebuildVisiblePrograms()
{
    const int prevProg = selectedProgram();
    visibleProgs_.clear();
    const auto q = filter_.trim().toLowerCase();
    for (int p = 0; p < kPrograms; ++p) {
        if (q.isNotEmpty()) {
            const auto it = names_[bank_].find(p);
            const auto num = juce::String(p + 1).paddedLeft('0', 3);
            const bool matchNum = num.contains(q);
            const bool matchName = it != names_[bank_].end() && it->second.first.toLowerCase().contains(q);
            const bool matchCat = it != names_[bank_].end() && type_ == 0
                && juce::String(g2::edit::categoryName(it->second.second)).toLowerCase().contains(q);
            if (!matchNum && !matchName && !matchCat)
                continue;
        }
        visibleProgs_.push_back(p);
    }
    if (sortMode_ != 0) {
        std::stable_sort(visibleProgs_.begin(), visibleProgs_.end(), [&](int a, int b) {
            const auto ia = names_[bank_].find(a), ib = names_[bank_].find(b);
            const bool ha = ia != names_[bank_].end(), hb = ib != names_[bank_].end();
            if (ha != hb)
                return ha;
            if (!ha)
                return a < b;
            if (sortMode_ == 2 && type_ == 0 && ia->second.second != ib->second.second)
                return ia->second.second < ib->second.second;
            const int cmp = ia->second.first.compareIgnoreCase(ib->second.first);
            return cmp != 0 ? cmp < 0 : a < b;
        });
    }
    programs_.updateContent();
    if (prevProg >= 0) {
        if (const auto it = std::find(visibleProgs_.begin(), visibleProgs_.end(), prevProg); it != visibleProgs_.end())
            programs_.selectRow(static_cast<int>(it - visibleProgs_.begin()));
    }
    programs_.repaint();
}

void SynthMemoryPane::updateButtons()
{
    const bool ready = synth_.ready() && !transferring();
    const int p = selectedProgram();
    const bool used = p >= 0 && names_[bank_].count(p);
    slotSeg_.setVisible(type_ == 0);
    slotLabel_.setVisible(type_ == 0);
    loadBtn_.setEnabled(ready && used);
    storeBtn_.setEnabled(ready && p >= 0);
    deleteBtn_.setEnabled(ready && used);
    importBank_.setEnabled(ready);
    exportBank_.setEnabled(ready && !names_[bank_].empty());
    deleteBank_.setEnabled(ready && !names_[bank_].empty());
    storeBtn_.setButtonText(type_ == 0 ? "Store Slot " + slotLetter(targetSlot()) + " Here"
                                       : juce::String("Store Perf Here"));
    cancelTransfer_.setVisible(transferring());
    resized();
}

void SynthMemoryPane::loadSelected(int overrideSlot)
{
    const int p = selectedProgram();
    if (!synth_.ready() || p < 0 || !names_[bank_].count(p))
        return;
    const int slot = overrideSlot >= 0 ? overrideSlot : targetSlot();
    const auto bank = static_cast<std::uint8_t>(bank_), prog = static_cast<std::uint8_t>(p);
    if (openInEditor_.getToggleState())
        confirmDiscard_([safe = juce::Component::SafePointer<SynthMemoryPane>(this), slot, bank, prog] {
            if (safe)
                safe->synth_.loadFromBank(slot, bank, prog, true);
        });
    else
        synth_.loadFromBank(slot, bank, prog, false);
}

void SynthMemoryPane::storeSelected(int overrideSlot)
{
    const int p = selectedProgram();
    if (!synth_.ready() || p < 0)
        return;
    const int slot = overrideSlot >= 0 ? overrideSlot : targetSlot();
    const auto bank = static_cast<std::uint8_t>(bank_), prog = static_cast<std::uint8_t>(p);
    const auto it = names_[bank_].find(p);
    if (it == names_[bank_].end()) {
        synth_.storeToBank(slot, bank, prog);
        return;
    }
    juce::AlertWindow::showOkCancelBox(
        juce::MessageBoxIconType::QuestionIcon, "Replace " + it->second.first + "?",
        "Bank " + juce::String(bank_ + 1) + ", " + juce::String(p + 1) + " holds \"" + it->second.first
            + "\". Store over it? The synth's copy cannot be recovered.",
        "Replace", "Cancel", this,
        juce::ModalCallbackFunction::create([safe = juce::Component::SafePointer<SynthMemoryPane>(this), slot, bank, prog](int r) {
            if (safe && r == 1)
                safe->synth_.storeToBank(slot, bank, prog);
        }));
}

void SynthMemoryPane::deleteSelected()
{
    const int p = selectedProgram();
    if (!synth_.ready() || p < 0 || !names_[bank_].count(p))
        return;
    const auto name = names_[bank_][p].first;
    const auto bank = static_cast<std::uint8_t>(bank_), prog = static_cast<std::uint8_t>(p);
    const int type = type_;
    juce::AlertWindow::showOkCancelBox(
        juce::MessageBoxIconType::WarningIcon, "Delete \"" + name + "\" from Synth?",
        "Delete Bank " + juce::String(bank_ + 1) + ", " + juce::String(p + 1) + " (\"" + name + "\") from the synth's flash memory?",
        "Delete", "Cancel", this,
        juce::ModalCallbackFunction::create([safe = juce::Component::SafePointer<SynthMemoryPane>(this), type, bank, prog](int r) {
            if (safe && r == 1)
                safe->synth_.deleteFromBank(type, bank, prog);
        }));
}

void SynthMemoryPane::confirmDeleteBank()
{
    if (!synth_.ready() || names_[bank_].empty())
        return;
    const int count = static_cast<int>(names_[bank_].size());
    const auto bank = static_cast<std::uint8_t>(bank_);
    const int type = type_;
    juce::AlertWindow::showOkCancelBox(
        juce::MessageBoxIconType::WarningIcon,
        "Delete Bank " + juce::String(bank_ + 1) + "?",
        "Delete all " + juce::String(count) + (type == 0 ? " patches" : " performances")
            + " in Bank " + juce::String(bank_ + 1) + " from the synth's flash memory? This cannot be undone.",
        "Delete Bank", "Cancel", this,
        juce::ModalCallbackFunction::create([safe = juce::Component::SafePointer<SynthMemoryPane>(this), type, bank](int r) {
            if (safe && r == 1)
                safe->synth_.deleteBank(type, bank);
        }));
}

void SynthMemoryPane::showProgramMenu(int row)
{
    if (!juce::isPositiveAndBelow(row, static_cast<int>(visibleProgs_.size())))
        return;
    programs_.selectRow(row);
    const int p = visibleProgs_[static_cast<std::size_t>(row)];
    const bool ready = synth_.ready() && !transferring();
    const bool used = names_[bank_].count(p) != 0;
    juce::PopupMenu menu;
    if (type_ == 0) {
        for (int s = 0; s < 4; ++s)
            menu.addItem(10 + s, "Load into Slot " + slotLetter(s), ready && used);
        menu.addSeparator();
        for (int s = 0; s < 4; ++s)
            menu.addItem(20 + s, "Store Slot " + slotLetter(s) + " Here", ready);
    } else {
        menu.addItem(14, "Load Performance", ready && used);
        menu.addItem(24, "Store Performance Here", ready);
    }
    menu.addSeparator();
    menu.addItem(30, "Delete from Synth", ready && used);
    menu.showMenuAsync(juce::PopupMenu::Options(), [safe = juce::Component::SafePointer<SynthMemoryPane>(this)](int id) {
        if (!safe || id <= 0)
            return;
        if (id >= 10 && id <= 14)
            safe->loadSelected(id - 10);
        else if (id >= 20 && id <= 24)
            safe->storeSelected(id - 20);
        else if (id == 30)
            safe->deleteSelected();
    });
}

void SynthMemoryPane::startBankImport()
{
    if (!synth_.ready())
        return;
    if (synth_.link() && synth_.link()->state().settings.memoryProtect) {
        juce::AlertWindow::showMessageBoxAsync(
            juce::MessageBoxIconType::WarningIcon, "Memory Protect Is On",
            "Turn off Memory Protect in Synth > Synth Settings... before importing a bank into the synth.", "OK", this);
        return;
    }
    const auto ext = type_ == 0 ? "*.pch2;*.pchList" : "*.prf2;*.pchList";
    const auto initialDir = rememberedBankFolder(kLastBankImportFolderKey, kLastBankExportFolderKey);
    chooser_ = std::make_unique<juce::FileChooser>(
        "Select a folder of " + juce::String(type_ == 0 ? ".pch2 patches" : ".prf2 performances")
            + " to import into Bank " + juce::String(bank_ + 1),
        initialDir, ext);
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [safe = juce::Component::SafePointer<SynthMemoryPane>(this)](const juce::FileChooser& fc) {
                              const auto dir = fc.getResult();
                              if (!safe || !dir.isDirectory())
                                  return;
                              const auto parent = dir.getParentDirectory();
                              saveRememberedBankFolder(
                                  kLastBankImportFolderKey,
                                  (parent.isDirectory() && parent != dir) ? parent : dir);
                              safe->beginImportFromFolder(dir);
                          });
}

void SynthMemoryPane::beginImportFromFolder(const juce::File& dir)
{
    if (!synth_.ready() || synth_.link() == nullptr)
        return;
    std::vector<ImportItem> items;
    std::vector<BankImportMachine::Item> plan;
    const juce::String pattern = type_ == 0 ? "*.pch2" : "*.prf2";
    const auto lists = dir.findChildFiles(juce::File::findFiles, false, "*.pchList");
    if (!lists.isEmpty()) {
        juce::StringArray lines;
        lists[0].readLines(lines);
        for (const auto& raw : lines) {
            const auto line = raw.trim();
            if (line.isEmpty())
                continue;
            const int sep = line.indexOfAnyOf(" \t=:");
            if (sep > 0) {
                const int num = line.substring(0, sep).getIntValue();
                const auto fname = line.substring(sep + 1).trim();
                const auto f = dir.getChildFile(fname);
                if (num >= 0 && num < kPrograms && f.existsAsFile()) {
                    items.push_back({static_cast<std::uint8_t>(num), f});
                    plan.push_back({static_cast<std::uint8_t>(num),
                                    g2::edit::modularName(f.getFileNameWithoutExtension().toStdString())});
                }
            }
        }
    }
    if (items.empty()) {
        auto files = dir.findChildFiles(juce::File::findFiles, false, pattern);
        files.sort();
        for (int i = 0; i < files.size() && i < kPrograms; ++i) {
            items.push_back({static_cast<std::uint8_t>(i), files[i]});
            plan.push_back({static_cast<std::uint8_t>(i),
                            g2::edit::modularName(files[i].getFileNameWithoutExtension().toStdString())});
        }
    }
    if (items.empty()) {
        status_.setText("No " + pattern + " files found in " + dir.getFileName(), juce::dontSendNotification);
        return;
    }
    const auto& synthState = synth_.link()->state();
    const int scratchSlot = (type_ == 0)
        ? chooseBankImportScratchSlot(targetSlot(), synthState.slotFocus, synth_.isPerformanceMode())
        : targetSlot();
    const auto bank = static_cast<std::uint8_t>(bank_);
    const std::size_t occupied = BankImportMachine::countOccupied(synthState, type_, bank, plan);
    const juce::String where = type_ == 0 ? ("Slot " + slotLetter(scratchSlot)) : juce::String("the active performance");
    juce::String msg = "Import " + juce::String(static_cast<int>(items.size()))
                     + (type_ == 0 ? " patches" : " performances")
                     + " into Bank " + juce::String(bank + 1) + "?";
    if (occupied > 0)
        msg += "\n\nThis will overwrite " + juce::String(static_cast<int>(occupied))
             + " occupied flash program(s) in Bank " + juce::String(bank + 1)
             + ". Their existing contents cannot be recovered.";
    msg += "\n\n" + where
         + (type_ == 0 ? " will be used temporarily as a silent scratch buffer and restored afterwards."
                       : " will be used as a scratch buffer during import.");

    juce::AlertWindow::showOkCancelBox(
        juce::MessageBoxIconType::QuestionIcon, "Import Bank " + juce::String(bank + 1) + "?", msg,
        "Import", "Cancel", this,
        juce::ModalCallbackFunction::create(
            [safe = juce::Component::SafePointer<SynthMemoryPane>(this),
             capturedItems = std::move(items), capturedPlan = std::move(plan), scratchSlot, bank](int r) mutable {
                if (!safe || r != 1 || !safe->synth_.ready() || safe->synth_.link() == nullptr)
                    return;
                safe->importFiles_.clear();
                for (const auto& it : capturedItems)
                    safe->importFiles_[it.prog] = it.file;
                safe->savedScratchSlot_.reset();
                if (safe->type_ == 0 && juce::isPositiveAndBelow(scratchSlot, 4)) {
                    const auto& slotState = safe->synth_.link()->state().slots[static_cast<std::size_t>(scratchSlot)];
                    safe->savedScratchSlot_ = std::make_pair(scratchSlot, std::make_pair(slotState.patch, slotState.name));
                }
                safe->transferKind_ = TransferKind::Import;
                safe->synth_.setBulkTransferActive(true);
                safe->importer_.start(safe->type_, scratchSlot, bank, std::move(capturedPlan), 5000);
                safe->synth_.onFlashResult = [s = juce::Component::SafePointer<SynthMemoryPane>(safe)](const g2::proto::FlashResult& res) {
                    if (s && s->transferKind_ == TransferKind::Import) {
                        s->importer_.onFlashResult(res);
                        s->stepTransfer();
                    }
                };
                safe->updateButtons();
                safe->startTimer(20);
                safe->stepTransfer();
            }));
}

void SynthMemoryPane::startBankExport()
{
    if (!synth_.ready() || names_[bank_].empty())
        return;
    const auto initialDir = rememberedBankFolder(kLastBankExportFolderKey, kLastBankImportFolderKey);
    chooser_ = std::make_unique<juce::FileChooser>(
        "Choose a destination folder for Bank " + juce::String(bank_ + 1),
        initialDir);
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [safe = juce::Component::SafePointer<SynthMemoryPane>(this)](const juce::FileChooser& fc) {
                              const auto dir = fc.getResult();
                              if (!safe || !dir.isDirectory())
                                  return;
                              saveRememberedBankFolder(kLastBankExportFolderKey, dir);
                              safe->beginExportToFolder(dir);
                          });
}

void SynthMemoryPane::beginExportToFolder(const juce::File& dir)
{
    if (!synth_.ready() || synth_.link() == nullptr)
        return;
    std::vector<BankExportMachine::Item> items;
    for (const auto& [prog, pair] : names_[bank_])
        items.push_back({static_cast<std::uint8_t>(prog), pair.first.toStdString()});
    if (items.empty())
        return;
    const int scratchSlot = (type_ == 0)
        ? chooseBankImportScratchSlot(targetSlot(), synth_.link()->state().slotFocus, synth_.isPerformanceMode())
        : targetSlot();
    const auto bank = static_cast<std::uint8_t>(bank_);
    const juce::String where = type_ == 0 ? ("Slot " + slotLetter(scratchSlot)) : juce::String("the active performance");
    const juce::String msg = "Export " + juce::String(static_cast<int>(items.size()))
                           + (type_ == 0 ? " patches" : " performances")
                           + " from Bank " + juce::String(bank + 1) + " to \"" + dir.getFileName() + "\"?\n\n"
                           + (type_ == 0
                                  ? ("Exporting loads each entry temporarily into " + where + " and restores it afterwards.")
                                  : ("Exporting loads each entry into " + where + ", replacing its current contents."));
    juce::AlertWindow::showOkCancelBox(
        juce::MessageBoxIconType::QuestionIcon, "Export Bank " + juce::String(bank + 1) + "?", msg,
        "Export", "Cancel", this,
        juce::ModalCallbackFunction::create(
            [safe = juce::Component::SafePointer<SynthMemoryPane>(this),
             dir, capturedItems = std::move(items), scratchSlot, bank](int r) mutable {
                if (!safe || r != 1 || !safe->synth_.ready() || safe->synth_.link() == nullptr)
                    return;
                safe->exportDir_ = dir;
                safe->exportListLines_.clear();
                safe->savedScratchSlot_.reset();
                if (safe->type_ == 0 && juce::isPositiveAndBelow(scratchSlot, 4)) {
                    const auto& slotState = safe->synth_.link()->state().slots[static_cast<std::size_t>(scratchSlot)];
                    safe->savedScratchSlot_ = std::make_pair(scratchSlot, std::make_pair(slotState.patch, slotState.name));
                }
                safe->transferKind_ = TransferKind::Export;
                safe->synth_.setBulkTransferActive(true);
                safe->exporter_.start(safe->type_, scratchSlot, bank, std::move(capturedItems), 5000);
                safe->synth_.onSlotArrived = [s = juce::Component::SafePointer<SynthMemoryPane>(safe)](int slot) {
                    if (s && s->transferKind_ == TransferKind::Export) {
                        s->exporter_.onSlotChanged(slot);
                        s->stepTransfer();
                    }
                };
                safe->synth_.onPerformanceArrived = [s = juce::Component::SafePointer<SynthMemoryPane>(safe)] {
                    if (s && s->transferKind_ == TransferKind::Export) {
                        s->exporter_.onPerformanceChanged();
                        s->stepTransfer();
                    }
                };
                safe->updateButtons();
                safe->startTimer(20);
                safe->stepTransfer();
            }));
}

void SynthMemoryPane::cancelTransfer(const juce::String& reason)
{
    const bool wasImport = (transferKind_ == TransferKind::Import);
    const bool wasActive = (transferKind_ != TransferKind::None);
    stopTimer();
    importer_.cancel();
    exporter_.cancel();
    synth_.onSlotArrived = nullptr;
    synth_.onPerformanceArrived = nullptr;
    synth_.onFlashResult = nullptr;
    transferKind_ = TransferKind::None;
    auto saved = std::move(savedScratchSlot_);
    savedScratchSlot_.reset();
    if (saved && synth_.ready())
        synth_.restoreScratchSlot(saved->first, saved->second.first, saved->second.second);
    if (wasImport && synth_.ready())
        synth_.refreshFlashNames();
    if (wasActive)
        synth_.setBulkTransferActive(false);
    if (reason.isNotEmpty()) {
        status_.setText(reason, juce::dontSendNotification);
        status_.setTooltip(reason);
    }
    updateButtons();
}

void SynthMemoryPane::timerCallback()
{
    stepTransfer();
}

void SynthMemoryPane::stepTransfer()
{
    if (steppingTransfer_ || transferKind_ == TransferKind::None)
        return;
    if (!synth_.ready() || synth_.link() == nullptr) {
        cancelTransfer("Transfer stopped: synth disconnected");
        return;
    }
    struct Guard {
        bool& flag;
        ~Guard() { flag = false; }
    } guard{steppingTransfer_};
    steppingTransfer_ = true;

    const auto now = static_cast<std::uint64_t>(juce::Time::getMillisecondCounter());
    if (transferKind_ == TransferKind::Import) {
        const bool running = importer_.tick(now, [this](const BankImportMachine::Item& item, int scratchSlot, g2::u8 bank) -> bool {
            const auto it = importFiles_.find(item.prog);
            if (it == importFiles_.end())
                return false;
            juce::MemoryBlock mb;
            if (!it->second.loadFileAsData(mb))
                return false;
            try {
                const auto* bytes = static_cast<const std::uint8_t*>(mb.getData());
                const auto loaded = g2::load({bytes, mb.getSize()}, {true});
                if (type_ == 0 && !loaded.isPerformance())
                    return synth_.storePatchToBank(std::get<g2::Patch>(loaded.content), item.name, scratchSlot, bank, item.prog);
                if (type_ == 1 && loaded.isPerformance())
                    return synth_.storePerformanceToBank(std::get<g2::Performance>(loaded.content), item.name, bank, item.prog);
            } catch (const std::exception&) {
            }
            return false;
        });
        if (!running) {
            juce::String summary = "Imported " + juce::String(importer_.succeeded())
                                 + " of " + juce::String(static_cast<int>(importer_.total()))
                                 + " into Bank " + juce::String(importer_.bank() + 1);
            if (importer_.failed() > 0) {
                summary += " (" + juce::String(importer_.failed()) + " failed";
                if (!importer_.lastFailure().empty())
                    summary += ": " + juce::String(importer_.lastFailure());
                summary += ")";
            }
            cancelTransfer(summary);
            return;
        }
        if (const auto* cur = importer_.currentItem()) {
            const auto msg = "Importing " + juce::String(static_cast<int>(importer_.index()) + 1) + " / "
                           + juce::String(static_cast<int>(importer_.total())) + ": "
                           + juce::String(cur->name) + "...";
            status_.setText(msg, juce::dontSendNotification);
            status_.setTooltip(msg);
        }
        return;
    }

    if (transferKind_ == TransferKind::Export) {
        auto tickOnce = [&] {
            return exporter_.tick(
                now, synth_.link()->state(),
                [this](int slot, g2::u8 bank, g2::u8 prog) {
                    synth_.loadFromBank(slot, bank, prog, false);
                },
                [this](const BankExportMachine::Item& item, const g2::Patch& patch) -> bool {
                    try {
                        auto p = patch;
                        p.textHeader = g2::firmware::withFirmwareInfoHeader(
                            p.textHeader, g2::file::FileType::Patch, g2::firmware::analyze(p));
                        const auto bytes = g2::savePatch(p);
                        const auto safeBase = juce::String(g2::edit::fileNameForPatch(item.name)).trim();
                        const auto stem = safeBase.isEmpty() ? juce::String("Entry_") + juce::String(item.prog + 1) : safeBase;
                        juce::File out = exportDir_.getChildFile(stem + ".pch2");
                        for (int n = 2; out.existsAsFile(); ++n)
                            out = exportDir_.getChildFile(stem + "_" + juce::String(n) + ".pch2");
                        if (!bytes.empty() && out.replaceWithData(bytes.data(), bytes.size())) {
                            exportListLines_.add(juce::String(item.prog) + " " + out.getFileName());
                            return true;
                        }
                    } catch (const std::exception&) {
                    }
                    return false;
                },
                [this](const BankExportMachine::Item& item, const g2::Performance& perfIn) -> bool {
                    try {
                        auto perf = perfIn;
                        perf.textHeader = g2::firmware::withFirmwareInfoHeader(
                            perf.textHeader, g2::file::FileType::Performance, g2::firmware::analyze(perf));
                        const auto bytes = g2::savePerformance(perf);
                        const auto safeBase = juce::String(g2::edit::fileNameForPatch(item.name)).trim();
                        const auto stem = safeBase.isEmpty() ? juce::String("Entry_") + juce::String(item.prog + 1) : safeBase;
                        juce::File out = exportDir_.getChildFile(stem + ".prf2");
                        for (int n = 2; out.existsAsFile(); ++n)
                            out = exportDir_.getChildFile(stem + "_" + juce::String(n) + ".prf2");
                        if (!bytes.empty() && out.replaceWithData(bytes.data(), bytes.size())) {
                            exportListLines_.add(juce::String(item.prog) + " " + out.getFileName());
                            return true;
                        }
                    } catch (const std::exception&) {
                    }
                    return false;
                });
        };

        bool running = tickOnce();
        if (running && !exporter_.waiting())
            running = tickOnce();

        if (!running) {
            if (!exportListLines_.isEmpty()) {
                const juce::String listName = (type_ == 0 ? "PatchBank" : "PerfBank")
                                            + juce::String(exporter_.bank() + 1) + ".pchList";
                exportDir_.getChildFile(listName).replaceWithText(exportListLines_.joinIntoString("\n") + "\n");
            }
            juce::String summary = "Exported " + juce::String(exporter_.succeeded())
                                 + " of " + juce::String(static_cast<int>(exporter_.total()))
                                 + " from Bank " + juce::String(exporter_.bank() + 1)
                                 + " to " + exportDir_.getFileName();
            if (exporter_.failed() > 0)
                summary += " (" + juce::String(exporter_.failed()) + " failed)";
            cancelTransfer(summary);
            return;
        }
        if (const auto* cur = exporter_.currentItem()) {
            const auto msg = "Exporting " + juce::String(static_cast<int>(exporter_.index()) + 1) + " / "
                           + juce::String(static_cast<int>(exporter_.total())) + ": "
                           + juce::String(cur->name) + "...";
            status_.setText(msg, juce::dontSendNotification);
            status_.setTooltip(msg);
        }
    }
}

} // namespace g2ui::library_ui
