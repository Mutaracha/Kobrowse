#ifndef KOBROWSE_TRASH_VIEW_STATE_H
#define KOBROWSE_TRASH_VIEW_STATE_H

#include <QString>

// Keep trash-related visibility and navigation decisions out of the widget
// construction path so the view state can be tested without a Kobo device.
struct TrashViewState {
    bool showTrashButton;
    bool showEmptyTrashButton;
    bool showParentRow;

    TrashViewState(bool trashButton, bool emptyTrashButton, bool parentRow)
        : showTrashButton(trashButton), showEmptyTrashButton(emptyTrashButton),
          showParentRow(parentRow) {}
};

inline TrashViewState trashViewState(const QString &root, const QString &trash,
                                     const QString &path, bool trashEnabled,
                                     bool restoreFolderPicker = false) {
    return TrashViewState(trashEnabled,
                          path == trash && !restoreFolderPicker,
                          path != root && path != trash);
}

#endif
