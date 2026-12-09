#ifndef KOBROWSE_BROWSER_COMMANDS_H
#define KOBROWSE_BROWSER_COMMANDS_H

#include <QString>

namespace BrowserMenu {
enum MenuAction { ActCopy, ActCut, ActDelete, ActZip, ActHome, ActRename, ActPaste, ActClose,
                  ActMkdir, ActCreateText, ActOpenAsText, ActRestore, ActRestoreHere,
                  ActCancelRestore, ActRescanOpen, ActTrashInfo };
}

namespace BrowserCommands {
enum class Kind { None, Copy, Cut, Trash, Delete, Zip, SetHome, Rename, Paste, Mkdir,
                  CreateText, OpenText, Restore, RestoreHere, CancelRestore, RescanOpen,
                  TrashInfo, ReopenPickerMenu, ClearSelection };

struct Context {
    QString pendingBook, pendingText, singleSelection;
    bool trashEnabled, insideTrashPath, restorePicker;
};

struct Command { Kind kind; QString path; };

// Snapshot-dependent routing only. The browser still presents prompts and
// delegates actual filesystem work to its existing services.
inline Command resolve(int action, const Context &context) {
    using namespace BrowserMenu;
    using K = Kind;
    switch (action) {
    case ActCopy: return {K::Copy, {}};
    case ActCut: return {K::Cut, {}};
    case ActDelete: return {context.trashEnabled && !context.insideTrashPath ? K::Trash : K::Delete, {}};
    case ActZip: return {K::Zip, {}};
    case ActHome: return {K::SetHome, context.singleSelection};
    case ActRename: return {K::Rename, {}};
    case ActPaste: return {K::Paste, {}};
    case ActMkdir: return {K::Mkdir, {}};
    case ActCreateText: return {K::CreateText, {}};
    case ActOpenAsText: return {K::OpenText, context.pendingText.isEmpty() ? context.singleSelection : context.pendingText};
    case ActTrashInfo: return {K::TrashInfo, {}};
    case ActRestore: return {K::Restore, {}};
    case ActRestoreHere: return {K::RestoreHere, {}};
    case ActCancelRestore: return {K::CancelRestore, {}};
    case ActRescanOpen: return {context.pendingBook.isEmpty() ? K::None : K::RescanOpen, context.pendingBook};
    case ActClose:
        if (context.restorePicker) return {K::ReopenPickerMenu, {}};
        if (context.pendingBook.isEmpty() && context.pendingText.isEmpty()) return {K::ClearSelection, {}};
        return {K::None, {}};
    default: return {K::None, {}};
    }
}
} // namespace BrowserCommands
#endif
