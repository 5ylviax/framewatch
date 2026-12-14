#pragma once

#include <QWidget>

#include "clips/clip_status.h"

// "Forward declarations": they tell the compiler these classes exist, so the
// pointers below compile. The full headers are only included in the .cpp,
// which keeps this header light for every file that includes it.
class QHBoxLayout;
class QComboBox;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QMediaPlayer;
class QPushButton;
class TrimSlider;
class QTabBar;
class ScreenshotBrowser;

// Videos and saved clips share one player and editor.
class ClipBrowser : public QWidget
{
    Q_OBJECT

public:
    explicit ClipBrowser(QWidget* parent = nullptr);
    void clearSavedData();
    void exportSettings();

private:
    QHBoxLayout* createTimeline();
    void scanVideosFolder();
    void scanExports();
    QListWidgetItem* addClip(const QFileInfo& file, bool saved = false);
    void showOnly(int height);              // 0 = show every clip
    void updateTotals();
    void playClip(QListWidgetItem* item);
    void togglePlayPause();
    void updateClipActions();
    void rateSelected(int stars);
    enum class Action { Check, Repair, Export };
    void runAction(Action action);
    void saveFrame();
    void deleteClip();
    void setClipWarning(QListWidgetItem* item, QString reason);
    void updateWarning(QListWidgetItem* item);
    void checkDecodeErrors();
    void flagWhilePlaying(QListWidgetItem* item, const QString& reason);

    // Widgets the functions above need to reach. Qt deletes them
    // automatically because they're children of this widget.
    QListWidget*  m_clipList  = nullptr;
    QTabBar* m_tabs = nullptr;
    ScreenshotBrowser* m_screenshots = nullptr;
    bool m_saved = false;
    QComboBox* m_ratingFilter = nullptr;
    QPushButton* m_stars[5] = {};
    QPushButton* m_clearRating = nullptr;
    QLabel*       m_totals    = nullptr;
    QLabel*       m_warning   = nullptr;
    QLabel*       m_info      = nullptr;
    QPushButton*  m_playPause = nullptr;
    QPushButton*  m_repair    = nullptr;
    QPushButton* m_check = nullptr;
    TrimSlider* m_trim = nullptr;
    QLabel* m_range = nullptr;
    QPushButton* m_export = nullptr;
    QPushButton* m_frame = nullptr;
    QPushButton*  m_delete    = nullptr;
    QMediaPlayer* m_player    = nullptr;

    ClipStatusStore m_statusStore;   // broken clips found in earlier sessions
    int m_filterHeight = 0;

    qint64 m_firstErrorAt = -1;      // playback position (ms) of the first decoding error, -1 = none yet
};
