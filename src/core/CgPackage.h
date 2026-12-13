#ifndef CGPACKAGE_H
#define CGPACKAGE_H

#include <QByteArray>
#include <QImage>
#include <QJsonObject>
#include <QMap>
#include <QRectF>
#include <QString>
#include <string>
#include <unordered_map>
#include <vector>
#include "LCharacter.h"
#include "LFormat.h"

class GfxSequenceData;

enum class CgItemType {
    Box = 0,
    Text = 1,
    Image = 2,
    Crawl = 3,
    DateTime = 4,
    Timer = 5
};

enum class CgAnimPreset {
    None = 0,
    Fade = 1,
    SlideLeft = 2,
    SlideRight = 3,
    SlideBottom = 4,
    SlideTop = 5
};

enum class CgStarterPreset {
    Empty = 0,
    LowerThird2Line = 1,
    BreakingCrawlClock = 2,
    ScorebugTimer = 3,
    CornerClockBug = 4
};

struct CgTemplateEntry {
    QString name;
    QString packagePath;
    QImage previewImage;
};

struct CgLayerItem {
    QString id;
    QString name;
    CgItemType type = CgItemType::Text;
    bool visible = true;

    // Logical canvas coordinates (1920x1080 reference by default)
    float x = 120.0f;
    float y = 860.0f;
    float w = 720.0f;
    float h = 90.0f;
    int opacity = 100; // 0..100

    // Box / Background style
    QString fillColor = QStringLiteral("#0f172a");
    int gradientMode = 0; // 0=Solid, 1=Vertical, 2=Horizontal
    QString gradientColor2 = QStringLiteral("#1e3a8a");
    int bgAlpha = 0;      // 0..100 (for Box default is 90; for Text default is 0)
    int radius = 8;       // px
    int borderWidth = 0;  // px
    QString borderColor = QStringLiteral("#38bdf8");
    int borderAlpha = 100;
    int shadowAlpha = 0;  // 0..100 (Box items set 45; Text/Logo default 0)
    float shadowOffsetX = 0.0f;
    float shadowOffsetY = 4.0f;
    QString shadowColor = QStringLiteral("#000000");

    // Text / Crawl / DateTime / Timer typography
    QString text = QStringLiteral("TITLE TEXT");
    QString fontFamily = QStringLiteral("Sans Serif");
    int fontSize = 38;
    QString textColor = QStringLiteral("#ffffff");
    QString hAlign = QStringLiteral("Left");   // Left, Center, Right
    QString vAlign = QStringLiteral("Center"); // Top, Center, Bottom
    int padding = 14;
    bool autoShrink = true;
    int outlineWidth = 0;
    QString outlineColor = QStringLiteral("#000000");
    int textShadowAlpha = 50;
    float textShadowOffsetX = 1.0f;
    float textShadowOffsetY = 2.0f;

    // Image (stored inside .n2mcg package under assetKey)
    QString assetKey;        // e.g. "assets/a1b2c3d4_logo.png"
    QString runtimeFilePath; // extracted cache file path
    bool aspectLock = true;

    // Crawl specifics (-5..+5 px/frame, default -1 = smooth right-to-left)
    float crawlSpeed = -1.0f;
    QString crawlSeparator = QStringLiteral("   •   ");

    // DateTime specifics
    QString dateTimeFormat = QStringLiteral("HH:mm:ss");

    // Timer specifics
    int timerMode = 0;           // 0=CountDown, 1=CountUp
    int timerFormat = 0;         // 0=mm:ss, 1=HH:mm:ss, 2=mmm:ss
    int timerInitialSec = 300;   // Default 05:00 for countdown (or start offset for count-up)
    int timerTargetSec = 2700;   // Default 45:00 max for count-up (0 = unlimited)

    QJsonObject toJson() const;
    static CgLayerItem fromJson(const QJsonObject &o);
};

class CgProjectData {
public:
    CgProjectData();

    void clear();
    void loadStarterPreset(CgStarterPreset preset, int canvasW = 1920, int canvasH = 1080);

    bool saveToPackage(const QString &packagePath, const QImage &previewImg = QImage());
    bool loadFromPackage(const QString &packagePath);

    QByteArray serializeToPackageBytes(const QImage &previewImg = QImage());
    QByteArray toPackageBytes() const;
    bool deserializeFromPackageBytes(const QByteArray &pkgBytes, const QString &sourcePath = QString());

    QJsonObject toManifestJson() const;
    bool loadFromManifestJson(const QJsonObject &root);

    static CgProjectData fromGfxSequence(const GfxSequenceData &gfx);
    QJsonObject toGfxSequenceJson() const;

    // Import an external image file into the self-contained package asset map & cache
    QString importImageAsset(const QString &sourceImagePath);
    QString resolveAssetRuntimePath(const QString &assetKey) const;

    const QString &name() const { return m_name; }
    void setName(const QString &n) { m_name = n; }

    const QString &packagePath() const { return m_packagePath; }
    void setPackagePath(const QString &p) { m_packagePath = p; }

    const QImage &previewImage() const { return m_previewImage; }
    void setPreviewImage(const QImage &img) { m_previewImage = img; }

    int refCanvasWidth() const { return m_refWidth; }
    int refCanvasHeight() const { return m_refHeight; }
    void setRefCanvasSize(int w, int h);

    CgAnimPreset animPreset() const { return m_animPreset; }
    void setAnimPreset(CgAnimPreset p) { m_animPreset = p; }

    int animDurationMs() const { return m_animDurationMs; }
    void setAnimDurationMs(int ms) { m_animDurationMs = ms; }

    std::vector<CgLayerItem> &items() { return m_items; }
    const std::vector<CgLayerItem> &items() const { return m_items; }

    QString nextItemId() const;
    bool hasDynamicTimeItems() const;
    bool hasTimerItem() const;
    int primaryTimerInitialSeconds() const;

    // Timing helpers matching baked LCharacter sequence
    int bakedTotalFrames(double fps) const;
    int bakedInStopFrame(double fps) const;
    int bakedOutStartFrame(double fps) const;

    void applyToCharacter(LCharacter *cg,
                          const videoFormatProps &vf,
                          int currentTimerSeconds,
                          bool parkAtInStop = false,
                          bool preservePlayhead = false) const;

    bool updateLiveTextInCharacter(LCharacter *cg, const QString &itemId, const QString &newText) const;

    static QString formatDateTimeItem(const CgLayerItem &item);
    static QString formatTimerSeconds(int totalSeconds, int timerFormat);
    static std::vector<CgTemplateEntry> scanPackages();

private:
    void ensureCacheExtracted();

    QString m_name = QStringLiteral("Custom CG");
    QString m_packagePath;
    QString m_cacheDir;
    QImage m_previewImage;
    int m_refWidth = 1920;
    int m_refHeight = 1080;
    CgAnimPreset m_animPreset = CgAnimPreset::SlideBottom;
    int m_animDurationMs = 450;
    std::vector<CgLayerItem> m_items;
    QMap<QString, QByteArray> m_embeddedAssets;
    mutable std::unordered_map<std::string, std::vector<LCGFrameState>> m_bakedStatesByItem;
};

#endif // CGPACKAGE_H
