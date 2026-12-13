#include "GfxSequenceLoader.h"
#include "LCharacter.h"

#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRectF>
#include <QSet>
#include <algorithm>
#include <cmath>

namespace {

enum class KfType {
    PositionX = 0,
    PositionY = 1,
    Width = 2,
    Height = 3,
    Opacity = 4,
    Rotation = 5,
    BorderWidth = 6,
    FontSize = 7,
    TextColor = 8,
    FillColor = 9,
    BgColor = 10,
    LetterSpacing = 11,
    Padding = 12,
    BgRadius = 13,
    BgAlpha = 14,
    BgShadowOffsetX = 15,
    BgShadowOffsetY = 16,
    BgShadowAlpha = 17,
    BgShadowColor = 18,
    TextShadowOffsetX = 19,
    TextShadowOffsetY = 20,
    TextShadowAlpha = 21,
    TextShadowColor = 22,
    BorderColor = 23,
    BorderAlpha = 24,
    OutlineColor = 25,
    OutlineWidth = 26,
    BgGradientColor2 = 27,
    AnchorX = 28,
    AnchorY = 29,
    CrawlSpeed = 30,
    CrawlSepPadding = 31,
    TickerMoveDuration = 32,
    FlareCropLeft = 42,
    FlareCropTop = 43,
    FlareCropRight = 44,
    FlareCropBottom = 45
};

struct KfNode {
    int frame = 0;
    double value = 0.0;
    QString colorVal;
};

static std::vector<KfNode> extractTrack(const QJsonArray &tracksArr, KfType targetType) {
    std::vector<KfNode> out;
    const int targetInt = static_cast<int>(targetType);
    for (const QJsonValue &tv : tracksArr) {
        const QJsonObject trObj = tv.toObject();
        if (trObj.value("type").toInt(-1) == targetInt) {
            const QJsonArray kfArr = trObj.value("keyframes").toArray();
            out.reserve(static_cast<size_t>(kfArr.size()));
            for (const QJsonValue &kv : kfArr) {
                const QJsonObject ko = kv.toObject();
                KfNode n;
                n.frame = ko.value("frame").toInt(0);
                n.value = ko.value("value").toDouble(0.0);
                n.colorVal = ko.value("colorVal").toString();
                out.push_back(n);
            }
            std::sort(out.begin(), out.end(), [](const KfNode &a, const KfNode &b) {
                return a.frame < b.frame;
            });
            break;
        }
    }
    return out;
}

static double evalDouble(const std::vector<KfNode> &kfs, int frame, double defVal) {
    if (kfs.empty())
        return defVal;
    if (frame <= kfs.front().frame)
        return kfs.front().value;
    if (frame >= kfs.back().frame)
        return kfs.back().value;
    for (size_t i = 0; i + 1 < kfs.size(); ++i) {
        if (frame >= kfs[i].frame && frame <= kfs[i + 1].frame) {
            const int span = kfs[i + 1].frame - kfs[i].frame;
            if (span <= 0)
                return kfs[i].value;
            const double t = static_cast<double>(frame - kfs[i].frame) / static_cast<double>(span);
            return kfs[i].value + t * (kfs[i + 1].value - kfs[i].value);
        }
    }
    return defVal;
}

static QColor parseColorOrDefault(const QString &s, const QColor &def) {
    if (s.isEmpty())
        return def;
    if (s == QLatin1String("transparent"))
        return QColor(0, 0, 0, 0);
    const QColor c(s);
    return c.isValid() ? c : def;
}

static QColor evalColor(const std::vector<KfNode> &kfs, int frame, const QColor &defColor) {
    if (kfs.empty())
        return defColor;
    if (frame <= kfs.front().frame)
        return parseColorOrDefault(kfs.front().colorVal, defColor);
    if (frame >= kfs.back().frame)
        return parseColorOrDefault(kfs.back().colorVal, defColor);
    for (size_t i = 0; i + 1 < kfs.size(); ++i) {
        if (frame >= kfs[i].frame && frame <= kfs[i + 1].frame) {
            const int span = kfs[i + 1].frame - kfs[i].frame;
            if (span <= 0)
                return parseColorOrDefault(kfs[i].colorVal, defColor);
            const double t = static_cast<double>(frame - kfs[i].frame) / static_cast<double>(span);
            const QColor c1 = parseColorOrDefault(kfs[i].colorVal, defColor);
            const QColor c2 = parseColorOrDefault(kfs[i + 1].colorVal, defColor);
            return QColor(
                static_cast<int>(c1.red() + t * (c2.red() - c1.red())),
                static_cast<int>(c1.green() + t * (c2.green() - c1.green())),
                static_cast<int>(c1.blue() + t * (c2.blue() - c1.blue())),
                static_cast<int>(c1.alpha() + t * (c2.alpha() - c1.alpha())));
        }
    }
    return defColor;
}

} // namespace

QString GfxSequenceData::findMatchingPreviewPng(const QString &gfxsPath) {
    const QFileInfo fi(gfxsPath);
    const QString candidate = fi.dir().filePath(fi.completeBaseName() + QStringLiteral(".png"));
    if (QFileInfo::exists(candidate))
        return candidate;
    return QString();
}

std::vector<GfxTemplateEntry> GfxSequenceData::scanTemplates() {
    std::vector<GfxTemplateEntry> results;
    QSet<QString> seenRelative;

    QStringList roots;
    const QString appDir = QCoreApplication::applicationDirPath();
    if (!appDir.isEmpty()) {
        roots << QDir(appDir).filePath(QStringLiteral("templates/gfx"));
        roots << QDir(appDir).filePath(QStringLiteral("../Resources/templates/gfx"));
        roots << QDir(appDir).filePath(QStringLiteral("../share/now2mix/templates/gfx"));
        roots << QDir(appDir).filePath(QStringLiteral("../templates/gfx"));
        roots << QDir(appDir).filePath(QStringLiteral("../../templates/gfx"));
    }
    roots << QDir::current().filePath(QStringLiteral("templates/gfx"));

    for (const QString &rootPath : roots) {
        QDir dir(rootPath);
        if (!dir.exists())
            continue;

        const QString baseAbs = dir.canonicalPath().isEmpty() ? dir.absolutePath() : dir.canonicalPath();
        QDir baseDir(baseAbs);

        QDirIterator it(baseDir.absolutePath(),
                        QStringList{QStringLiteral("*.gfxs"), QStringLiteral("*.n2gfxs")},
                        QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString path = it.next();
            const QFileInfo fi(path);
            const QString relKey = baseDir.relativeFilePath(fi.absoluteFilePath()).toLower();
            if (relKey.isEmpty() || seenRelative.contains(relKey))
                continue;
            seenRelative.insert(relKey);

            GfxTemplateEntry entry;
            entry.name = fi.completeBaseName();
            entry.gfxsPath = fi.absoluteFilePath();
            entry.previewPngPath = findMatchingPreviewPng(entry.gfxsPath);
            results.push_back(entry);
        }

        // Use first non-empty templates/gfx directory
        if (!results.empty())
            break;
    }

    std::sort(results.begin(), results.end(), [](const GfxTemplateEntry &a, const GfxTemplateEntry &b) {
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    return results;
}

void GfxSequenceData::clear() {
    m_loaded = false;
    m_filePath.clear();
    m_previewPngPath.clear();
    m_name.clear();
    m_totalFrames = 150;
    m_inStopFrame = 0;
    m_outStartFrame = 0;
    m_loopFrame = 0;
    m_hasLoop = false;
    m_fps = 30.0;
    m_root = QJsonObject();
    m_editableItems.clear();
    m_bakedStatesByItem.clear();
}

bool GfxSequenceData::loadFromFile(const QString &filePath) {
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly))
        return false;

    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    f.close();
    if (doc.isNull() || !doc.isObject())
        return false;

    return loadFromJson(doc.object(), QFileInfo(filePath).absoluteFilePath());
}

bool GfxSequenceData::loadFromJson(const QJsonObject &root, const QString &sourceFilePath) {
    m_root = root;
    m_filePath = sourceFilePath;
    m_previewPngPath = sourceFilePath.isEmpty() ? QString() : findMatchingPreviewPng(sourceFilePath);
    m_name = root.value("name").toString(sourceFilePath.isEmpty()
                                             ? QStringLiteral("GFX")
                                             : QFileInfo(sourceFilePath).completeBaseName());
    m_fps = std::max(1.0, root.value("fps").toDouble(30.0));
    m_totalFrames = std::max(1, root.value("totalFrames").toInt(150));
    m_inStopFrame = root.value("inStopFrame").toInt(0);
    m_outStartFrame = root.value("outStartFrame").toInt(0);
    m_hasLoop = root.value("hasLoop").toBool(false);
    m_loopFrame = m_hasLoop ? root.value("loopFrame").toInt(0) : -1;

    m_editableItems.clear();
    const QJsonArray itemsArr = root.value("items").toArray();
    for (const QJsonValue &iv : itemsArr) {
        const QJsonObject io = iv.toObject();
        const QString typeStr = io.value("typeStr").toString();
        GfxEditableItem ed;
        ed.id = io.value("id").toString();
        ed.name = io.value("name").toString(ed.id);
        ed.typeStr = typeStr;
        ed.textContent = io.value("textContent").toString();
        ed.filePath = resolveAssetPath(io.value("filePath").toString());
        if (ed.isTextType() || ed.isImageType()) {
            m_editableItems.push_back(ed);
        }
    }

    m_loaded = true;
    return true;
}

QString GfxSequenceData::resolveAssetPath(const QString &rawPath) const {
    if (rawPath.isEmpty())
        return QString();
    const QFileInfo fi(rawPath);
    if (fi.isAbsolute() && fi.exists())
        return fi.absoluteFilePath();
    if (!m_filePath.isEmpty()) {
        const QString rel = QFileInfo(m_filePath).dir().filePath(rawPath);
        if (QFileInfo::exists(rel))
            return QFileInfo(rel).absoluteFilePath();
    }
    return rawPath;
}

void GfxSequenceData::applyToCharacter(LCharacter *cg, const videoFormatProps &vf, bool preservePlayhead) const {
    if (!cg)
        return;

    videoFormatProps clampedVf = vf;
    const videoProps mvVp = getVideoProps(vf.setVideoFormat);
    const int mvW = vf.width > 0 ? vf.width : mvVp.width;
    const int mvH = vf.height > 0 ? vf.height : mvVp.height;
    if (mvW > 1920 || mvH > 1080) {
        clampedVf.setVideoFormat = vF::Custom;
        clampedVf.width = 1920;
        clampedVf.height = 1080;
        if (clampedVf.fps <= 0.0 && mvVp.fps > 0.0) {
            clampedVf.fps = mvVp.fps;
        }
    }

    const int oldFrame = preservePlayhead ? cg->getPlaybackFrame() : 0;
    cg->clear();
    m_bakedStatesByItem.clear();
    cg->setVideoFormat(clampedVf);

    if (!m_loaded) {
        cg->forceUpdate();
        return;
    }

    const QJsonArray itemsArr = m_root.value("items").toArray();
    for (const QJsonValue &iv : itemsArr) {
        const QJsonObject io = iv.toObject();
        const std::string itemId = io.value("id").toString().toStdString();
        const QString name = io.value("name").toString();
        const QString type = io.value("typeStr").toString();
        const QJsonObject rectObj = io.value("baseRect").toObject();
        const double baseX = rectObj.value("x").toDouble(0.0);
        const double baseY = rectObj.value("y").toDouble(0.0);
        const double baseW = rectObj.value("w").toDouble(300.0);
        const double baseH = rectObj.value("h").toDouble(60.0);
        const int startFrame = io.value("startFrame").toInt(0);
        const int endFrame = io.value("endFrame").toInt(m_totalFrames);
        const double defRot = io.value("rotation").toDouble(0.0);
        const double defAncX = io.value("anchorX").toDouble(0.5);
        const double defAncY = io.value("anchorY").toDouble(0.5);

        const QString fillColorStr = io.value("fillColor").toString();
        const QString bgColorStr = io.value("bgColor").toString();
        const QString bgGrad2Str = io.value("bgGradientColor2").toString("#000000");
        const int bgGradientMode = io.value("bgGradient").isBool()
                                       ? (io.value("bgGradient").toBool() ? 1 : 0)
                                       : io.value("bgGradient").toInt(0);
        const double defBorderW = io.value("borderWidth").toDouble(0.0);
        const QString defBorderCol = io.value("borderColor").toString("#ffffff");
        const int defBorderAlpha = io.value("borderAlpha").toInt(100);
        const int defBgAlpha = io.value("bgAlpha").toInt(100);
        const int defBgRadius = io.value("bgRadius").toInt(0);
        const double defBgShX = io.value("bgShadowOffsetX").toDouble(0.0);
        const double defBgShY = io.value("bgShadowOffsetY").toDouble(0.0);
        const int defBgShA = io.value("bgShadowAlpha").toInt(0);
        const QString defBgShCol = io.value("bgShadowColor").toString("#000000");

        const QString fontName = io.value("font").toString("Arial");
        const int defFontSize = io.value("fontSize").toInt(28);
        const QString defTextCol = io.value("textColor").toString("#ffffff");
        const QString textContent = io.value("textContent").toString();
        const double defLetSpace = io.value("letterSpacing").toDouble(0.0);
        const bool autoShrink = io.value("autoShrink").toBool(false);
        const int defPadding = io.value("padding").toInt(0);
        const double defOutlineW = io.value("textBorderWidth").toDouble(0.0);
        const QString defOutlineCol = io.value("textBorderColor").toString("#000000");
        const QString hAlign = io.value("hAlign").toString("Left");
        const QString vAlign = io.value("vAlign").toString("Center");
        const double defTxtShX = io.value("textShadowOffsetX").toDouble(0.0);
        const double defTxtShY = io.value("textShadowOffsetY").toDouble(0.0);
        const int defTxtShA = io.value("textShadowAlpha").toInt(0);
        const QString defTxtShCol = io.value("textShadowColor").toString("#000000");

        const QString textMove = io.value("textMove").toString("Up");
        const double defTextSpeed = io.value("textSpeed").toDouble(50.0);
        const QString sepImg = resolveAssetPath(io.value("separatorImage").toString());
        const QString txtSep = io.value("textSeparator").toString(" *** ");
        const int defSepPad = io.value("separatorPadding").toInt(10);
        const double defMoveDur = io.value("textMoveDuration").toDouble(5.0);

        const QString resolvedFile = resolveAssetPath(io.value("filePath").toString());
        const QString resolvedSeqDir = resolveAssetPath(io.value("imageSeqFolder").toString());
        const double imgSeqFps = io.value("imageSeqFps").toDouble(25.0);
        const bool aspectLock = io.value("aspectLock").toBool(true);
        const bool itemLoop = io.value("loop").toBool(true);
        const int defCropL = io.value("cropLeft").toInt(0);
        const int defCropT = io.value("cropTop").toInt(0);
        const int defCropR = io.value("cropRight").toInt(0);
        const int defCropB = io.value("cropBottom").toInt(0);

        const QJsonArray tracks = io.value("tracks").toArray();
        const auto trPosX = extractTrack(tracks, KfType::PositionX);
        const auto trPosY = extractTrack(tracks, KfType::PositionY);
        const auto trW = extractTrack(tracks, KfType::Width);
        const auto trH = extractTrack(tracks, KfType::Height);
        const auto trOp = extractTrack(tracks, KfType::Opacity);
        const auto trRot = extractTrack(tracks, KfType::Rotation);
        const auto trAncX = extractTrack(tracks, KfType::AnchorX);
        const auto trAncY = extractTrack(tracks, KfType::AnchorY);
        const auto trFontSz = extractTrack(tracks, KfType::FontSize);
        const auto trTxtCol = extractTrack(tracks, KfType::TextColor);
        const auto trFillCol = extractTrack(tracks, KfType::FillColor);
        const auto trBgCol = extractTrack(tracks, KfType::BgColor);
        const auto trBgGrad2 = extractTrack(tracks, KfType::BgGradientColor2);
        const auto trBgAlpha = extractTrack(tracks, KfType::BgAlpha);
        const auto trBgRad = extractTrack(tracks, KfType::BgRadius);
        const auto trBdrW = extractTrack(tracks, KfType::BorderWidth);
        const auto trBdrCol = extractTrack(tracks, KfType::BorderColor);
        const auto trBdrAlpha = extractTrack(tracks, KfType::BorderAlpha);
        const auto trOutW = extractTrack(tracks, KfType::OutlineWidth);
        const auto trOutCol = extractTrack(tracks, KfType::OutlineColor);
        const auto trLetSp = extractTrack(tracks, KfType::LetterSpacing);
        const auto trPad = extractTrack(tracks, KfType::Padding);
        const auto trBgShX = extractTrack(tracks, KfType::BgShadowOffsetX);
        const auto trBgShY = extractTrack(tracks, KfType::BgShadowOffsetY);
        const auto trBgShA = extractTrack(tracks, KfType::BgShadowAlpha);
        const auto trBgShCol = extractTrack(tracks, KfType::BgShadowColor);
        const auto trTxtShX = extractTrack(tracks, KfType::TextShadowOffsetX);
        const auto trTxtShY = extractTrack(tracks, KfType::TextShadowOffsetY);
        const auto trTxtShA = extractTrack(tracks, KfType::TextShadowAlpha);
        const auto trTxtShCol = extractTrack(tracks, KfType::TextShadowColor);
        const auto trCrawlSpd = extractTrack(tracks, KfType::CrawlSpeed);
        const auto trCrawlPad = extractTrack(tracks, KfType::CrawlSepPadding);
        const auto trTickDur = extractTrack(tracks, KfType::TickerMoveDuration);
        const auto trCropL = extractTrack(tracks, KfType::FlareCropLeft);
        const auto trCropT = extractTrack(tracks, KfType::FlareCropTop);
        const auto trCropR = extractTrack(tracks, KfType::FlareCropRight);
        const auto trCropB = extractTrack(tracks, KfType::FlareCropBottom);

        std::vector<LCGFrameState> states;
        states.reserve(static_cast<size_t>(m_totalFrames));

        std::vector<LCGTextProps> textVec;
        std::vector<LCGCrawlProps> crawlVec;
        std::vector<LCGTickerProps> tickerVec;
        std::vector<LCGImageProps> imgVec;
        std::vector<LCGImageSeqProps> seqVec;
        std::vector<LCGVideoProps> vidVec;
        std::vector<LCGRectProps> rectVec;
        std::vector<LCGCircleProps> circleVec;
        std::vector<LCGFlareProps> flareVec;

        const bool isBoxOrCircle = (type == QLatin1String("Box") || type == QLatin1String("Circle"));

        for (int f = 0; f < m_totalFrames; ++f) {
            const double fx = evalDouble(trPosX, f, baseX);
            const double fy = evalDouble(trPosY, f, baseY);
            const double fw = std::max(1.0, evalDouble(trW, f, baseW));
            const double fh = std::max(1.0, evalDouble(trH, f, baseH));
            const double op = evalDouble(trOp, f, 1.0);
            const bool vis = (op > 0.0) && (f >= startFrame && f <= endFrame);

            LCGFrameState st;
            st.x = static_cast<int>(fx);
            st.y = static_cast<int>(fy);
            st.w = static_cast<int>(fw);
            st.h = static_cast<int>(fh);
            st.alpha = static_cast<float>(op);
            st.show = vis;
            st.rotation = static_cast<float>(evalDouble(trRot, f, defRot));
            st.anchorX = static_cast<float>(evalDouble(trAncX, f, defAncX));
            st.anchorY = static_cast<float>(evalDouble(trAncY, f, defAncY));
            states.push_back(st);

            auto fillBg = [&](auto &p) {
                QColor bgCol = evalColor(trBgCol, f, parseColorOrDefault(bgColorStr, QColor(0, 0, 0, 0)));
                if (isBoxOrCircle) {
                    const QColor defFill = fillColorStr.isEmpty() ? QColor("#2980B9") : QColor(fillColorStr);
                    bgCol = evalColor(trFillCol, f, defFill);
                }
                const double animBgA = evalDouble(trBgAlpha, f, defBgAlpha);
                p.bgColor = bgCol.name(QColor::HexArgb).toStdString();
                p.bgAlpha = static_cast<int>(animBgA * 2.55);

                if (isBoxOrCircle) {
                    if (bgGradientMode > 0) {
                        p.bgType = (bgGradientMode == 2) ? "GradientHorizontal" : "Gradient";
                        p.bgGradientStartColor = bgCol.name(QColor::HexArgb).toStdString();
                        p.bgGradientEndColor = evalColor(trBgGrad2, f, QColor(bgGrad2Str)).name(QColor::HexArgb).toStdString();
                    } else {
                        p.bgType = "Solid";
                    }
                } else {
                    if (animBgA <= 0.0 || bgColorStr.isEmpty() || bgColorStr == QLatin1String("transparent")) {
                        p.bgType = "None";
                    } else if (bgGradientMode > 0) {
                        p.bgType = (bgGradientMode == 2) ? "GradientHorizontal" : "Gradient";
                        p.bgGradientStartColor = bgCol.name(QColor::HexArgb).toStdString();
                        p.bgGradientEndColor = evalColor(trBgGrad2, f, QColor(bgGrad2Str)).name(QColor::HexArgb).toStdString();
                    } else {
                        p.bgType = "Solid";
                    }
                }

                if constexpr (requires { p.bgRadius; }) {
                    p.bgRadius = static_cast<int>(evalDouble(trBgRad, f, defBgRadius));
                }
                p.bgShadowOffsetX = static_cast<float>(evalDouble(trBgShX, f, defBgShX));
                p.bgShadowOffsetY = static_cast<float>(evalDouble(trBgShY, f, defBgShY));
                p.bgShadowAlpha = static_cast<int>(evalDouble(trBgShA, f, defBgShA) * 2.55);
                p.bgShadowColor = evalColor(trBgShCol, f, QColor(defBgShCol)).name(QColor::HexArgb).toStdString();

                p.borderSize = static_cast<int>(evalDouble(trBdrW, f, defBorderW));
                p.borderColor = evalColor(trBdrCol, f, QColor(defBorderCol)).name(QColor::HexArgb).toStdString();
                p.borderAlpha = static_cast<int>(evalDouble(trBdrAlpha, f, defBorderAlpha) * 2.55);
            };

            auto fillText = [&](LCGTextProps &tp) {
                tp.font = fontName.toStdString();
                tp.fontSize = static_cast<int>(evalDouble(trFontSz, f, defFontSize));
                const QColor tc = evalColor(trTxtCol, f, parseColorOrDefault(defTextCol, Qt::white));
                tp.color = tc.name(QColor::HexArgb).toStdString();
                tp.textAlpha = tc.alpha();
                tp.letterSpacing = static_cast<float>(evalDouble(trLetSp, f, defLetSpace));
                tp.autoShrink = autoShrink;
                tp.padding = static_cast<int>(evalDouble(trPad, f, defPadding));
                tp.outlineSize = static_cast<int>(evalDouble(trOutW, f, defOutlineW));
                tp.outlineColor = evalColor(trOutCol, f, QColor(defOutlineCol)).name(QColor::HexArgb).toStdString();
                tp.hAlign = hAlign.toStdString();
                tp.vAlign = vAlign.toStdString();
                fillBg(tp);
                tp.textShadowOffsetX = static_cast<float>(evalDouble(trTxtShX, f, defTxtShX));
                tp.textShadowOffsetY = static_cast<float>(evalDouble(trTxtShY, f, defTxtShY));
                tp.textShadowAlpha = static_cast<int>(evalDouble(trTxtShA, f, defTxtShA) * 2.55);
                tp.textShadowColor = evalColor(trTxtShCol, f, QColor(defTxtShCol)).name(QColor::HexArgb).toStdString();
                tp.text = (textContent.isEmpty() ? name : textContent).toStdString();
            };

            if (type == QLatin1String("Crawl")) {
                LCGCrawlProps cp;
                fillText(cp);
                cp.textMove = textMove.toStdString();
                cp.textSpeed = static_cast<float>(evalDouble(trCrawlSpd, f, defTextSpeed));
                cp.separatorImage = sepImg.toStdString();
                cp.textSeparator = txtSep.toStdString();
                cp.separatorPadding = static_cast<int>(evalDouble(trCrawlPad, f, defSepPad));
                crawlVec.push_back(cp);
            } else if (type == QLatin1String("Ticker")) {
                LCGTickerProps tp;
                fillText(tp);
                tp.textMove = textMove.toStdString();
                tp.textMoveDuration = static_cast<float>(evalDouble(trTickDur, f, defMoveDur));
                tickerVec.push_back(tp);
            } else if (type == QLatin1String("Text") || type == QLatin1String("Clock") || type == QLatin1String("Count")) {
                LCGTextProps tp;
                fillText(tp);
                textVec.push_back(tp);
            } else if (type == QLatin1String("Image")) {
                LCGImageProps ip;
                ip.path = resolvedFile.toStdString();
                ip.cropLeft = static_cast<int>(evalDouble(trCropL, f, defCropL));
                ip.cropTop = static_cast<int>(evalDouble(trCropT, f, defCropT));
                ip.cropRight = static_cast<int>(evalDouble(trCropR, f, defCropR));
                ip.cropBottom = static_cast<int>(evalDouble(trCropB, f, defCropB));
                ip.stretchMode = aspectLock ? 1 : 0;
                ip.aspectLock = aspectLock;
                fillBg(ip);
                imgVec.push_back(ip);
            } else if (type == QLatin1String("ImageSeq")) {
                LCGImageSeqProps sp;
                sp.folder = resolvedSeqDir.toStdString();
                sp.fps = imgSeqFps;
                sp.loop = itemLoop;
                sp.cropLeft = static_cast<int>(evalDouble(trCropL, f, defCropL));
                sp.cropTop = static_cast<int>(evalDouble(trCropT, f, defCropT));
                sp.cropRight = static_cast<int>(evalDouble(trCropR, f, defCropR));
                sp.cropBottom = static_cast<int>(evalDouble(trCropB, f, defCropB));
                sp.aspectLock = aspectLock;
                fillBg(sp);
                seqVec.push_back(sp);
            } else if (type == QLatin1String("Video")) {
                LCGVideoProps vp;
                vp.path = resolvedFile.toStdString();
                vp.cropLeft = static_cast<int>(evalDouble(trCropL, f, defCropL));
                vp.cropTop = static_cast<int>(evalDouble(trCropT, f, defCropT));
                vp.cropRight = static_cast<int>(evalDouble(trCropR, f, defCropR));
                vp.cropBottom = static_cast<int>(evalDouble(trCropB, f, defCropB));
                vp.aspectLock = aspectLock;
                fillBg(vp);
                vidVec.push_back(vp);
            } else if (type == QLatin1String("Box")) {
                LCGRectProps rp;
                fillBg(rp);
                rectVec.push_back(rp);
            } else if (type == QLatin1String("Circle")) {
                LCGCircleProps cp;
                fillBg(cp);
                circleVec.push_back(cp);
            } else if (type == QLatin1String("Flare")) {
                LCGFlareProps fp;
                fp.rayLength = static_cast<float>(io.value("rayLength").toDouble(200.0));
                fp.wingStrength = static_cast<float>(io.value("wingStrength").toDouble(20.0));
                fp.centerHotspot = static_cast<float>(io.value("centerHotspot").toDouble(0.35));
                fp.centerStretch = static_cast<float>(io.value("centerStretch").toDouble(1.0));
                fp.brightness = io.value("brightness").toInt(220);
                fp.rotationSpeed = static_cast<float>(io.value("rotationSpeed").toDouble(30.0));
                fp.angle = io.value("angle").toInt(1);
                fp.horizontalFade = static_cast<float>(io.value("horizontalFade").toDouble(0.2));
                fp.verticalFade = static_cast<float>(io.value("verticalFade").toDouble(0.1));
                fp.color = evalColor(trFillCol, f, QColor("#FFEE88")).name(QColor::HexArgb).toStdString();
                flareVec.push_back(fp);
            }
        }

        const int x0 = states.empty() ? static_cast<int>(baseX) : states[0].x;
        const int y0 = states.empty() ? static_cast<int>(baseY) : states[0].y;
        const int w0 = states.empty() ? static_cast<int>(baseW) : states[0].w;
        const int h0 = states.empty() ? static_cast<int>(baseH) : states[0].h;

        m_bakedStatesByItem[itemId] = states;

        if (type == QLatin1String("Crawl") && !crawlVec.empty()) {
            cg->addItem(itemId, x0, y0, w0, h0, crawlVec[0]);
            cg->setItemBakedFrames(itemId, states, crawlVec);
        } else if (type == QLatin1String("Ticker") && !tickerVec.empty()) {
            cg->addItem(itemId, x0, y0, w0, h0, tickerVec[0]);
            cg->setItemBakedFrames(itemId, states, tickerVec);
        } else if ((type == QLatin1String("Text") || type == QLatin1String("Clock") || type == QLatin1String("Count")) && !textVec.empty()) {
            cg->addItem(itemId, x0, y0, w0, h0, textVec[0]);
            cg->setItemBakedFrames(itemId, states, textVec);
        } else if (type == QLatin1String("Image") && !imgVec.empty()) {
            cg->addItem(itemId, x0, y0, w0, h0, imgVec[0]);
            cg->setItemBakedFrames(itemId, states, imgVec);
        } else if (type == QLatin1String("ImageSeq") && !seqVec.empty()) {
            cg->addItem(itemId, x0, y0, w0, h0, seqVec[0]);
            cg->setItemBakedFrames(itemId, states, seqVec);
        } else if (type == QLatin1String("Video") && !vidVec.empty()) {
            cg->addItem(itemId, x0, y0, w0, h0, vidVec[0]);
            cg->setItemBakedFrames(itemId, states, vidVec);
        } else if (type == QLatin1String("Box") && !rectVec.empty()) {
            cg->addItem(itemId, x0, y0, w0, h0, rectVec[0]);
            cg->setItemBakedFrames(itemId, states, rectVec);
        } else if (type == QLatin1String("Circle") && !circleVec.empty()) {
            cg->addItem(itemId, x0, y0, w0, h0, circleVec[0]);
            cg->setItemBakedFrames(itemId, states, circleVec);
        } else if (type == QLatin1String("Flare") && !flareVec.empty()) {
            cg->addItem(itemId, x0, y0, w0, h0, flareVec[0]);
            cg->setItemBakedFrames(itemId, states, flareVec);
        }
    }

    cg->setPlaybackSequence(m_totalFrames, m_inStopFrame, m_outStartFrame, m_loopFrame, m_hasLoop);

    if (preservePlayhead) {
        cg->seekPlayback(std::clamp(oldFrame, 0, std::max(0, m_totalFrames - 1)));
    }
    if (!cg->isPlaying()) {
        cg->startPlayback();
    }
    cg->forceUpdate();
}

bool GfxSequenceData::updateItemTextLive(LCharacter *cg, const QString &itemId, const QString &newText) {
    if (!m_loaded)
        return false;

    bool found = false;
    QJsonArray itemsArr = m_root.value("items").toArray();
    for (int i = 0; i < itemsArr.size(); ++i) {
        QJsonObject io = itemsArr[i].toObject();
        if (io.value("id").toString() == itemId) {
            io["textContent"] = newText;
            itemsArr[i] = io;
            found = true;
            break;
        }
    }
    if (!found)
        return false;
    m_root["items"] = itemsArr;

    for (auto &ed : m_editableItems) {
        if (ed.id == itemId) {
            ed.textContent = newText;
            break;
        }
    }

    if (cg) {
        const std::string sid = itemId.toStdString();
        const std::string sText = newText.toStdString();
        if (LCGItem *base = cg->getItem(sid)) {
            if (auto *ti = dynamic_cast<LCGTextItem *>(base)) {
                LCGTextProps propsCopy = ti->props;
                propsCopy.text = sText;
                cg->updateItem(sid, static_cast<int>(ti->x), static_cast<int>(ti->y),
                               ti->w, ti->h, ti->alpha, ti->show, propsCopy);
                auto stIt = m_bakedStatesByItem.find(sid);
                if (!ti->bakedProps.empty() && stIt != m_bakedStatesByItem.end() && !stIt->second.empty()) {
                    std::vector<LCGTextProps> bakedCopy = ti->bakedProps;
                    for (auto &bp : bakedCopy)
                        bp.text = sText;
                    cg->setItemBakedFrames(sid, stIt->second, bakedCopy);
                }
            } else if (auto *tk = dynamic_cast<LCGTickerItem *>(base)) {
                LCGTickerProps propsCopy = tk->tickerProps;
                propsCopy.text = sText;
                cg->updateItem(sid, static_cast<int>(tk->x), static_cast<int>(tk->y),
                               tk->w, tk->h, tk->alpha, tk->show, propsCopy);
                auto stIt = m_bakedStatesByItem.find(sid);
                if (!tk->bakedProps.empty() && stIt != m_bakedStatesByItem.end() && !stIt->second.empty()) {
                    std::vector<LCGTickerProps> bakedCopy = tk->bakedProps;
                    for (auto &bp : bakedCopy)
                        bp.text = sText;
                    cg->setItemBakedFrames(sid, stIt->second, bakedCopy);
                }
            } else if (auto *cr = dynamic_cast<LCGCrawlItem *>(base)) {
                LCGCrawlProps propsCopy = cr->crawlProps;
                propsCopy.text = sText;
                cg->updateItem(sid, static_cast<int>(cr->x), static_cast<int>(cr->y),
                               cr->w, cr->h, cr->alpha, cr->show, propsCopy);
                auto stIt = m_bakedStatesByItem.find(sid);
                if (!cr->bakedProps.empty() && stIt != m_bakedStatesByItem.end() && !stIt->second.empty()) {
                    std::vector<LCGCrawlProps> bakedCopy = cr->bakedProps;
                    for (auto &bp : bakedCopy)
                        bp.text = sText;
                    cg->setItemBakedFrames(sid, stIt->second, bakedCopy);
                }
            }
            cg->forceUpdate();
        }
    }
    return true;
}

bool GfxSequenceData::updateItemImageLive(LCharacter *cg, const QString &itemId, const QString &newImagePath) {
    if (!m_loaded)
        return false;

    bool found = false;
    QJsonArray itemsArr = m_root.value("items").toArray();
    for (int i = 0; i < itemsArr.size(); ++i) {
        QJsonObject io = itemsArr[i].toObject();
        if (io.value("id").toString() == itemId) {
            io["filePath"] = newImagePath;
            itemsArr[i] = io;
            found = true;
            break;
        }
    }
    if (!found)
        return false;
    m_root["items"] = itemsArr;

    for (auto &ed : m_editableItems) {
        if (ed.id == itemId) {
            ed.filePath = newImagePath;
            break;
        }
    }

    if (cg) {
        const std::string sid = itemId.toStdString();
        const std::string sPath = newImagePath.toStdString();
        if (auto *im = dynamic_cast<LCGImageItem *>(cg->getItem(sid))) {
            LCGImageProps propsCopy = im->imageProps;
            propsCopy.path = sPath;
            cg->updateItem(sid, static_cast<int>(im->x), static_cast<int>(im->y),
                           im->w, im->h, im->alpha, im->show, propsCopy);
            auto stIt = m_bakedStatesByItem.find(sid);
            if (!im->bakedProps.empty() && stIt != m_bakedStatesByItem.end() && !stIt->second.empty()) {
                std::vector<LCGImageProps> bakedCopy = im->bakedProps;
                for (auto &bp : bakedCopy)
                    bp.path = sPath;
                cg->setItemBakedFrames(sid, stIt->second, bakedCopy);
            }
            cg->forceUpdate();
        }
    }
    return true;
}
