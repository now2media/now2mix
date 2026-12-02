#ifndef GFXSEQUENCELOADER_H
#define GFXSEQUENCELOADER_H

#include <QJsonObject>
#include <QString>
#include <string>
#include <unordered_map>
#include <vector>
#include "LCharacter.h"
#include "LFormat.h"

struct GfxTemplateEntry {
    QString name;
    QString gfxsPath;
    QString previewPngPath;
};

struct GfxEditableItem {
    QString id;
    QString name;
    QString typeStr; // "Text", "Ticker", "Crawl", "Clock", "Count", "Image", "Video"
    QString textContent;
    QString filePath;

    bool isTextType() const {
        return typeStr == QLatin1String("Text") ||
               typeStr == QLatin1String("Ticker") ||
               typeStr == QLatin1String("Crawl") ||
               typeStr == QLatin1String("Clock") ||
               typeStr == QLatin1String("Count");
    }
    bool isImageType() const {
        return typeStr == QLatin1String("Image");
    }
};

class GfxSequenceData {
public:
    GfxSequenceData() = default;

    bool loadFromFile(const QString &filePath);
    bool loadFromJson(const QJsonObject &root, const QString &sourceFilePath = QString());
    void clear();

    bool isLoaded() const { return m_loaded; }
    QString filePath() const { return m_filePath; }
    QString previewPngPath() const { return m_previewPngPath; }
    QString name() const { return m_name; }
    int totalFrames() const { return m_totalFrames; }
    int inStopFrame() const { return m_inStopFrame; }
    int outStartFrame() const { return m_outStartFrame; }
    int loopFrame() const { return m_loopFrame; }
    bool hasLoop() const { return m_hasLoop; }
    double fps() const { return m_fps; }

    const std::vector<GfxEditableItem> &editableItems() const { return m_editableItems; }
    const QJsonObject &rawJson() const { return m_root; }

    void applyToCharacter(LCharacter *cg, const videoFormatProps &vf, bool preservePlayhead = false) const;
    bool updateItemTextLive(LCharacter *cg, const QString &itemId, const QString &newText);
    bool updateItemImageLive(LCharacter *cg, const QString &itemId, const QString &newImagePath);

    static std::vector<GfxTemplateEntry> scanTemplates();
    static QString findMatchingPreviewPng(const QString &gfxsPath);

private:
    QString resolveAssetPath(const QString &rawPath) const;

    bool m_loaded = false;
    QString m_filePath;
    QString m_previewPngPath;
    QString m_name;
    int m_totalFrames = 150;
    int m_inStopFrame = 0;
    int m_outStartFrame = 0;
    int m_loopFrame = 0;
    bool m_hasLoop = false;
    double m_fps = 30.0;

    QJsonObject m_root;
    std::vector<GfxEditableItem> m_editableItems;
    mutable std::unordered_map<std::string, std::vector<LCGFrameState>> m_bakedStatesByItem;
};

#endif // GFXSEQUENCELOADER_H
