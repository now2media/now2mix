#include "CgPackage.h"
#include "GfxSequenceLoader.h"
#include "LCharacter.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QStandardPaths>
#include <QUuid>
#include <algorithm>
#include <cmath>

namespace {

static constexpr const char *kN2McgMagic = "N2MCGPK1";
static constexpr quint32 kN2McgVersion = 1;

static bool isSafeRelativeAssetKey(const QString &key) {
    if (key.isEmpty() || QDir::isAbsolutePath(key) || key.contains(QLatin1Char(':')))
        return false;
    if (key.contains(QLatin1Char('\\')) || key.contains(QLatin1Char('\0')))
        return false;
    const QStringList parts = key.split(QLatin1Char('/'), Qt::KeepEmptyParts);
    for (const QString &seg : parts) {
        if (seg.isEmpty() || seg == QLatin1String(".") || seg == QLatin1String(".."))
            return false;
    }
    return true;
}

static double easeOutCubic(double t) {
    const double u = 1.0 - std::clamp(t, 0.0, 1.0);
    return 1.0 - (u * u * u);
}

static double easeInCubic(double t) {
    const double u = std::clamp(t, 0.0, 1.0);
    return u * u * u;
}

static QString sanitizeAssetFileName(const QString &rawName) {
    QString out;
    out.reserve(rawName.size());
    for (QChar ch : rawName) {
        if (ch.isLetterOrNumber() || ch == QLatin1Char('.') || ch == QLatin1Char('_') || ch == QLatin1Char('-')) {
            out.append(ch);
        } else {
            out.append(QLatin1Char('_'));
        }
    }
    if (out.isEmpty())
        return QStringLiteral("asset.png");
    return out;
}

static QString baseCacheRootDir() {
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (base.isEmpty()) {
        base = QDir::tempPath() + QStringLiteral("/now2mix");
    }
    return QDir(base).filePath(QStringLiteral("cg_cache"));
}

} // namespace

QJsonObject CgLayerItem::toJson() const {
    QJsonObject o;
    o["id"] = id;
    o["name"] = name;
    o["type"] = static_cast<int>(type);
    o["visible"] = visible;
    o["x"] = static_cast<double>(x);
    o["y"] = static_cast<double>(y);
    o["w"] = static_cast<double>(w);
    o["h"] = static_cast<double>(h);
    o["opacity"] = opacity;

    o["fill_color"] = fillColor;
    o["gradient_mode"] = gradientMode;
    o["gradient_color2"] = gradientColor2;
    o["bg_alpha"] = bgAlpha;
    o["radius"] = radius;
    o["border_width"] = borderWidth;
    o["border_color"] = borderColor;
    o["border_alpha"] = borderAlpha;
    o["shadow_alpha"] = shadowAlpha;
    o["shadow_ox"] = static_cast<double>(shadowOffsetX);
    o["shadow_oy"] = static_cast<double>(shadowOffsetY);
    o["shadow_color"] = shadowColor;

    o["text"] = text;
    o["font_family"] = fontFamily;
    o["font_size"] = fontSize;
    o["text_color"] = textColor;
    o["h_align"] = hAlign;
    o["v_align"] = vAlign;
    o["padding"] = padding;
    o["auto_shrink"] = autoShrink;
    o["outline_width"] = outlineWidth;
    o["outline_color"] = outlineColor;
    o["text_shadow_alpha"] = textShadowAlpha;
    o["text_shadow_ox"] = static_cast<double>(textShadowOffsetX);
    o["text_shadow_oy"] = static_cast<double>(textShadowOffsetY);

    o["asset_key"] = assetKey;
    o["aspect_lock"] = aspectLock;

    o["crawl_speed"] = static_cast<double>(crawlSpeed);
    o["crawl_separator"] = crawlSeparator;

    o["datetime_format"] = dateTimeFormat;

    o["timer_mode"] = timerMode;
    o["timer_format"] = timerFormat;
    o["timer_initial_sec"] = timerInitialSec;
    o["timer_target_sec"] = timerTargetSec;
    return o;
}

CgLayerItem CgLayerItem::fromJson(const QJsonObject &o) {
    CgLayerItem it;
    it.id = o.value("id").toString();
    it.name = o.value("name").toString(it.id);
    it.type = static_cast<CgItemType>(std::clamp(o.value("type").toInt(1), 0, 5));
    it.visible = o.value("visible").toBool(true);
    it.x = static_cast<float>(o.value("x").toDouble(120.0));
    it.y = static_cast<float>(o.value("y").toDouble(860.0));
    it.w = std::max(16.0f, static_cast<float>(o.value("w").toDouble(600.0)));
    it.h = std::max(16.0f, static_cast<float>(o.value("h").toDouble(80.0)));
    it.opacity = std::clamp(o.value("opacity").toInt(100), 0, 100);

    it.fillColor = o.value("fill_color").toString("#0f172a");
    it.gradientMode = std::clamp(o.value("gradient_mode").toInt(0), 0, 2);
    it.gradientColor2 = o.value("gradient_color2").toString("#1e3a8a");
    it.bgAlpha = std::clamp(o.value("bg_alpha").toInt(it.type == CgItemType::Box ? 90 : 0), 0, 100);
    it.radius = std::clamp(o.value("radius").toInt(8), 0, 100);
    it.borderWidth = std::clamp(o.value("border_width").toInt(0), 0, 40);
    it.borderColor = o.value("border_color").toString("#38bdf8");
    it.borderAlpha = std::clamp(o.value("border_alpha").toInt(100), 0, 100);
    it.shadowAlpha = std::clamp(o.value("shadow_alpha").toInt(it.type == CgItemType::Box ? 45 : 0), 0, 100);
    it.shadowOffsetX = static_cast<float>(o.value("shadow_ox").toDouble(0.0));
    it.shadowOffsetY = static_cast<float>(o.value("shadow_oy").toDouble(4.0));
    it.shadowColor = o.value("shadow_color").toString("#000000");

    it.text = o.value("text").toString();
    it.fontFamily = o.value("font_family").toString("Sans Serif");
    it.fontSize = std::clamp(o.value("font_size").toInt(36), 8, 300);
    it.textColor = o.value("text_color").toString("#ffffff");
    it.hAlign = o.value("h_align").toString("Left");
    it.vAlign = o.value("v_align").toString("Center");
    it.padding = std::clamp(o.value("padding").toInt(12), 0, 120);
    it.autoShrink = o.value("auto_shrink").toBool(true);
    it.outlineWidth = std::clamp(o.value("outline_width").toInt(0), 0, 24);
    it.outlineColor = o.value("outline_color").toString("#000000");
    it.textShadowAlpha = std::clamp(o.value("text_shadow_alpha").toInt(50), 0, 100);
    it.textShadowOffsetX = static_cast<float>(o.value("text_shadow_ox").toDouble(1.0));
    it.textShadowOffsetY = static_cast<float>(o.value("text_shadow_oy").toDouble(2.0));

    it.assetKey = o.value("asset_key").toString();
    it.aspectLock = o.value("aspect_lock").toBool(true);

    it.crawlSpeed = std::clamp(static_cast<float>(o.value("crawl_speed").toDouble(-1.0)), -5.0f, 5.0f);
    it.crawlSeparator = o.value("crawl_separator").toString("   •   ");

    it.dateTimeFormat = o.value("datetime_format").toString("HH:mm:ss");

    it.timerMode = std::clamp(o.value("timer_mode").toInt(0), 0, 1);
    it.timerFormat = std::clamp(o.value("timer_format").toInt(0), 0, 2);
    it.timerInitialSec = std::clamp(o.value("timer_initial_sec").toInt(300), 0, 864000);
    it.timerTargetSec = std::clamp(o.value("timer_target_sec").toInt(2700), 0, 864000);
    return it;
}

CgProjectData::CgProjectData() {
    m_cacheDir = QDir(baseCacheRootDir())
                     .filePath(QStringLiteral("live_") + QUuid::createUuid().toString(QUuid::Id128).left(12));
    loadStarterPreset(CgStarterPreset::LowerThird2Line, 1920, 1080);
}

void CgProjectData::clear() {
    m_items.clear();
    m_embeddedAssets.clear();
    m_bakedStatesByItem.clear();
    m_previewImage = QImage();
    m_packagePath.clear();
    m_name = QStringLiteral("Empty CG");
}

void CgProjectData::setRefCanvasSize(int w, int h) {
    m_refWidth = std::max(320, w);
    m_refHeight = std::max(180, h);
}

QString CgProjectData::nextItemId() const {
    int n = 1;
    while (true) {
        const QString cand = QStringLiteral("cg_%1").arg(n);
        const bool exists = std::any_of(m_items.begin(), m_items.end(),
                                        [&cand](const CgLayerItem &it) { return it.id == cand; });
        if (!exists)
            return cand;
        ++n;
    }
}

bool CgProjectData::hasDynamicTimeItems() const {
    return std::any_of(m_items.begin(), m_items.end(), [](const CgLayerItem &it) {
        return it.visible && (it.type == CgItemType::DateTime || it.type == CgItemType::Timer);
    });
}

bool CgProjectData::hasTimerItem() const {
    return std::any_of(m_items.begin(), m_items.end(), [](const CgLayerItem &it) {
        return it.visible && it.type == CgItemType::Timer;
    });
}

int CgProjectData::primaryTimerInitialSeconds() const {
    for (const auto &it : m_items) {
        if (it.type == CgItemType::Timer) {
            return it.timerInitialSec;
        }
    }
    return 0;
}

void CgProjectData::loadStarterPreset(CgStarterPreset preset, int canvasW, int canvasH) {
    m_items.clear();
    m_refWidth = std::max(320, canvasW);
    m_refHeight = std::max(180, canvasH);
    const float sx = static_cast<float>(m_refWidth) / 1920.0f;
    const float sy = static_cast<float>(m_refHeight) / 1080.0f;

    switch (preset) {
    case CgStarterPreset::Empty: {
        m_name = QStringLiteral("Empty CG");
        m_animPreset = CgAnimPreset::Fade;
        m_animDurationMs = 400;
        break;
    }
    case CgStarterPreset::LowerThird2Line: {
        m_name = QStringLiteral("Lower Third");
        m_animPreset = CgAnimPreset::SlideBottom;
        m_animDurationMs = 450;

        CgLayerItem bg;
        bg.id = QStringLiteral("cg_1");
        bg.name = QStringLiteral("Main Strap Box");
        bg.type = CgItemType::Box;
        bg.x = std::round(108.0f * sx);
        bg.y = std::round(866.0f * sy);
        bg.w = std::round(840.0f * sx);
        bg.h = std::round(118.0f * sy);
        bg.fillColor = QStringLiteral("#0b1324");
        bg.gradientMode = 2;
        bg.gradientColor2 = QStringLiteral("#1e3a8a");
        bg.bgAlpha = 92;
        bg.radius = 8;
        bg.borderWidth = 1;
        bg.borderColor = QStringLiteral("#38bdf8");
        bg.borderAlpha = 55;
        bg.shadowAlpha = 45;
        m_items.push_back(bg);

        CgLayerItem accent;
        accent.id = QStringLiteral("cg_2");
        accent.name = QStringLiteral("Accent Bar");
        accent.type = CgItemType::Box;
        accent.x = std::round(96.0f * sx);
        accent.y = std::round(866.0f * sy);
        accent.w = std::round(12.0f * sx);
        accent.h = std::round(118.0f * sy);
        accent.fillColor = QStringLiteral("#f97316");
        accent.gradientMode = 1;
        accent.gradientColor2 = QStringLiteral("#ea580c");
        accent.bgAlpha = 100;
        accent.radius = 4;
        accent.shadowAlpha = 0;
        m_items.push_back(accent);

        CgLayerItem title;
        title.id = QStringLiteral("cg_3");
        title.name = QStringLiteral("Headline / Speaker");
        title.type = CgItemType::Text;
        title.x = std::round(132.0f * sx);
        title.y = std::round(874.0f * sy);
        title.w = std::round(792.0f * sx);
        title.h = std::round(58.0f * sy);
        title.text = QStringLiteral("LIVE STUDIO GUEST");
        title.fontSize = std::max(14, static_cast<int>(std::round(40.0f * sy)));
        title.textColor = QStringLiteral("#ffffff");
        title.padding = 4;
        m_items.push_back(title);

        CgLayerItem sub;
        sub.id = QStringLiteral("cg_4");
        sub.name = QStringLiteral("Subtitle / Role");
        sub.type = CgItemType::Text;
        sub.x = std::round(134.0f * sx);
        sub.y = std::round(932.0f * sy);
        sub.w = std::round(790.0f * sx);
        sub.h = std::round(42.0f * sy);
        sub.text = QStringLiteral("Live Broadcast  •  Studio A");
        sub.fontSize = std::max(12, static_cast<int>(std::round(24.0f * sy)));
        sub.textColor = QStringLiteral("#93c5fd");
        sub.padding = 4;
        m_items.push_back(sub);
        break;
    }
    case CgStarterPreset::BreakingCrawlClock: {
        m_name = QStringLiteral("Breaking Crawl + Clock");
        m_animPreset = CgAnimPreset::SlideBottom;
        m_animDurationMs = 400;

        CgLayerItem bar;
        bar.id = QStringLiteral("cg_1");
        bar.name = QStringLiteral("Ticker Bar");
        bar.type = CgItemType::Box;
        bar.x = 0.0f;
        bar.y = std::round(1012.0f * sy);
        bar.w = static_cast<float>(m_refWidth);
        bar.h = std::round(68.0f * sy);
        bar.fillColor = QStringLiteral("#090d16");
        bar.bgAlpha = 94;
        bar.radius = 0;
        bar.borderWidth = 2;
        bar.borderColor = QStringLiteral("#dc2626");
        m_items.push_back(bar);

        CgLayerItem badge;
        badge.id = QStringLiteral("cg_2");
        badge.name = QStringLiteral("Breaking Tag");
        badge.type = CgItemType::Text;
        badge.x = 0.0f;
        badge.y = std::round(1012.0f * sy);
        badge.w = std::round(250.0f * sx);
        badge.h = std::round(68.0f * sy);
        badge.text = QStringLiteral("BREAKING");
        badge.fontSize = std::max(12, static_cast<int>(std::round(28.0f * sy)));
        badge.hAlign = QStringLiteral("Center");
        badge.fillColor = QStringLiteral("#dc2626");
        badge.bgAlpha = 100;
        badge.radius = 0;
        m_items.push_back(badge);

        CgLayerItem crawl;
        crawl.id = QStringLiteral("cg_3");
        crawl.name = QStringLiteral("News Crawl");
        crawl.type = CgItemType::Crawl;
        crawl.x = std::round(260.0f * sx);
        crawl.y = std::round(1014.0f * sy);
        crawl.w = std::round(1470.0f * sx);
        crawl.h = std::round(64.0f * sy);
        crawl.text = QStringLiteral("Live broadcast graphics  ***  Latest headlines and live studio updates");
        crawl.fontSize = std::max(12, static_cast<int>(std::round(28.0f * sy)));
        crawl.crawlSpeed = -1.0f;
        crawl.crawlSeparator = QStringLiteral("   •   ");
        m_items.push_back(crawl);

        CgLayerItem clk;
        clk.id = QStringLiteral("cg_4");
        clk.name = QStringLiteral("Live Clock");
        clk.type = CgItemType::DateTime;
        clk.x = std::round(1740.0f * sx);
        clk.y = std::round(1012.0f * sy);
        clk.w = std::round(180.0f * sx);
        clk.h = std::round(68.0f * sy);
        clk.dateTimeFormat = QStringLiteral("HH:mm:ss");
        clk.fontSize = std::max(12, static_cast<int>(std::round(27.0f * sy)));
        clk.hAlign = QStringLiteral("Center");
        clk.fillColor = QStringLiteral("#1e293b");
        clk.bgAlpha = 100;
        clk.radius = 0;
        m_items.push_back(clk);
        break;
    }
    case CgStarterPreset::ScorebugTimer: {
        m_name = QStringLiteral("Scorebug + Match Timer");
        m_animPreset = CgAnimPreset::SlideTop;
        m_animDurationMs = 400;

        CgLayerItem plate;
        plate.id = QStringLiteral("cg_1");
        plate.name = QStringLiteral("Score Plate");
        plate.type = CgItemType::Box;
        plate.x = std::round(78.0f * sx);
        plate.y = std::round(52.0f * sy);
        plate.w = std::round(540.0f * sx);
        plate.h = std::round(62.0f * sy);
        plate.fillColor = QStringLiteral("#0f172a");
        plate.gradientMode = 2;
        plate.gradientColor2 = QStringLiteral("#1e293b");
        plate.bgAlpha = 92;
        plate.radius = 8;
        plate.borderWidth = 1;
        plate.borderColor = QStringLiteral("#475569");
        plate.shadowAlpha = 45;
        m_items.push_back(plate);

        CgLayerItem scoreTxt;
        scoreTxt.id = QStringLiteral("cg_2");
        scoreTxt.name = QStringLiteral("Teams & Score");
        scoreTxt.type = CgItemType::Text;
        scoreTxt.x = std::round(92.0f * sx);
        scoreTxt.y = std::round(54.0f * sy);
        scoreTxt.w = std::round(365.0f * sx);
        scoreTxt.h = std::round(58.0f * sy);
        scoreTxt.text = QStringLiteral("HOME  2 - 1  AWAY");
        scoreTxt.fontSize = std::max(12, static_cast<int>(std::round(26.0f * sy)));
        scoreTxt.hAlign = QStringLiteral("Center");
        m_items.push_back(scoreTxt);

        CgLayerItem tmr;
        tmr.id = QStringLiteral("cg_3");
        tmr.name = QStringLiteral("Match Timer");
        tmr.type = CgItemType::Timer;
        tmr.x = std::round(468.0f * sx);
        tmr.y = std::round(52.0f * sy);
        tmr.w = std::round(150.0f * sx);
        tmr.h = std::round(62.0f * sy);
        tmr.timerMode = 1;   // CountUp
        tmr.timerFormat = 0; // mm:ss
        tmr.timerInitialSec = 0;
        tmr.timerTargetSec = 5400;
        tmr.fontSize = std::max(12, static_cast<int>(std::round(28.0f * sy)));
        tmr.hAlign = QStringLiteral("Center");
        tmr.fillColor = QStringLiteral("#ea580c");
        tmr.bgAlpha = 96;
        tmr.radius = 8;
        m_items.push_back(tmr);
        break;
    }
    case CgStarterPreset::CornerClockBug: {
        m_name = QStringLiteral("Corner Clock Bug");
        m_animPreset = CgAnimPreset::Fade;
        m_animDurationMs = 350;

        CgLayerItem dt;
        dt.id = QStringLiteral("cg_1");
        dt.name = QStringLiteral("Date & Clock");
        dt.type = CgItemType::DateTime;
        dt.x = std::round(1610.0f * sx);
        dt.y = std::round(48.0f * sy);
        dt.w = std::round(240.0f * sx);
        dt.h = std::round(54.0f * sy);
        dt.dateTimeFormat = QStringLiteral("HH:mm:ss");
        dt.fontSize = std::max(12, static_cast<int>(std::round(28.0f * sy)));
        dt.hAlign = QStringLiteral("Center");
        dt.fillColor = QStringLiteral("#0f172a");
        dt.bgAlpha = 85;
        dt.radius = 8;
        dt.borderWidth = 1;
        dt.borderColor = QStringLiteral("#38bdf8");
        m_items.push_back(dt);
        break;
    }
    }
}

QString CgProjectData::importImageAsset(const QString &sourceImagePath) {
    if (sourceImagePath.isEmpty())
        return QString();

    QFile f(sourceImagePath);
    if (!f.open(QIODevice::ReadOnly))
        return QString();
    const QByteArray bytes = f.readAll();
    f.close();
    if (bytes.isEmpty())
        return QString();

    const QByteArray hashHex = QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex().left(12);
    const QString cleanName = sanitizeAssetFileName(QFileInfo(sourceImagePath).fileName());
    const QString key = QStringLiteral("assets/%1_%2").arg(QString::fromLatin1(hashHex), cleanName);

    m_embeddedAssets.insert(key, bytes);
    ensureCacheExtracted();
    return key;
}

QString CgProjectData::resolveAssetRuntimePath(const QString &assetKey) const {
    if (assetKey.isEmpty() || m_cacheDir.isEmpty())
        return QString();
    const QString fullPath = QDir(m_cacheDir).filePath(assetKey);
    return QFileInfo::exists(fullPath) ? fullPath : QString();
}

void CgProjectData::ensureCacheExtracted() {
    if (m_embeddedAssets.isEmpty())
        return;

    if (m_cacheDir.isEmpty()) {
        m_cacheDir = QDir(baseCacheRootDir())
                         .filePath(QStringLiteral("pkg_") + QUuid::createUuid().toString(QUuid::Id128).left(12));
    }

    QDir rootDir(m_cacheDir);
    const QString cleanRoot = QDir::cleanPath(rootDir.absolutePath()) + QLatin1Char('/');
    rootDir.mkpath(QStringLiteral("assets"));

    for (auto it = m_embeddedAssets.constBegin(); it != m_embeddedAssets.constEnd(); ++it) {
        const QString relKey = it.key();
        const QByteArray &data = it.value();
        if (!isSafeRelativeAssetKey(relKey) || data.isEmpty())
            continue;

        const QString outPath = QDir::cleanPath(rootDir.filePath(relKey));
        if (!outPath.startsWith(cleanRoot))
            continue;
        QDir().mkpath(QFileInfo(outPath).absolutePath());

        QFileInfo existing(outPath);
        if (!existing.exists() || existing.size() != data.size()) {
            QFile out(outPath);
            if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                out.write(data);
                out.close();
            }
        }
    }

    for (auto &item : m_items) {
        if (item.type == CgItemType::Image && !item.assetKey.isEmpty()) {
            item.runtimeFilePath = resolveAssetRuntimePath(item.assetKey);
        }
    }
}

QJsonObject CgProjectData::toManifestJson() const {
    QJsonObject root;
    root["format"] = QStringLiteral("now2mix_cg");
    root["version"] = 1;
    root["name"] = m_name;
    root["ref_width"] = m_refWidth;
    root["ref_height"] = m_refHeight;
    root["anim_preset"] = static_cast<int>(m_animPreset);
    root["anim_duration_ms"] = m_animDurationMs;

    QJsonArray arr;
    for (const auto &it : m_items) {
        arr.append(it.toJson());
    }
    root["items"] = arr;
    return root;
}

bool CgProjectData::loadFromManifestJson(const QJsonObject &root) {
    if (root.isEmpty())
        return false;

    m_name = root.value("name").toString(QStringLiteral("Custom CG"));
    m_refWidth = std::max(320, root.value("ref_width").toInt(1920));
    m_refHeight = std::max(180, root.value("ref_height").toInt(1080));
    m_animPreset = static_cast<CgAnimPreset>(std::clamp(root.value("anim_preset").toInt(4), 0, 5));
    m_animDurationMs = std::clamp(root.value("anim_duration_ms").toInt(450), 100, 3000);

    m_items.clear();
    const QJsonArray arr = root.value("items").toArray();
    m_items.reserve(static_cast<size_t>(arr.size()));
    for (const QJsonValue &v : arr) {
        m_items.push_back(CgLayerItem::fromJson(v.toObject()));
    }
    return true;
}

QByteArray CgProjectData::serializeToPackageBytes(const QImage &previewImg) {
    if (!previewImg.isNull()) {
        m_previewImage = previewImg.scaled(320, 180, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }

    // Collect only assets actively referenced by items (keep package clean & compact)
    QSet<QString> usedKeys;
    for (auto &it : m_items) {
        if (it.type == CgItemType::Image) {
            if (it.assetKey.isEmpty() && !it.runtimeFilePath.isEmpty() && QFileInfo::exists(it.runtimeFilePath)) {
                it.assetKey = importImageAsset(it.runtimeFilePath);
            } else if (!it.assetKey.isEmpty() && !m_embeddedAssets.contains(it.assetKey) &&
                       !it.runtimeFilePath.isEmpty() && QFileInfo::exists(it.runtimeFilePath)) {
                QFile rf(it.runtimeFilePath);
                if (rf.open(QIODevice::ReadOnly)) {
                    m_embeddedAssets.insert(it.assetKey, rf.readAll());
                }
            }
            if (!it.assetKey.isEmpty()) {
                usedKeys.insert(it.assetKey);
            }
        }
    }

    const QByteArray manifestUtf8 = QJsonDocument(toManifestJson()).toJson(QJsonDocument::Compact);

    QByteArray previewPng;
    if (!m_previewImage.isNull()) {
        QBuffer pbuf(&previewPng);
        pbuf.open(QIODevice::WriteOnly);
        m_previewImage.save(&pbuf, "PNG");
    }

    QByteArray uncompressed;
    {
        QDataStream ds(&uncompressed, QIODevice::WriteOnly);
        ds.setVersion(QDataStream::Qt_6_0);
        ds << kN2McgVersion;
        ds << manifestUtf8;
        ds << previewPng;

        QMap<QString, QByteArray> filteredAssets;
        for (const QString &k : usedKeys) {
            if (m_embeddedAssets.contains(k)) {
                filteredAssets.insert(k, m_embeddedAssets.value(k));
            }
        }
        ds << static_cast<quint32>(filteredAssets.size());
        for (auto it = filteredAssets.constBegin(); it != filteredAssets.constEnd(); ++it) {
            ds << it.key() << it.value();
        }
    }

    QByteArray out;
    out.append(kN2McgMagic, 8);
    out.append(qCompress(uncompressed, 7));
    return out;
}

QByteArray CgProjectData::toPackageBytes() const {
    CgProjectData copy = *this;
    return copy.serializeToPackageBytes();
}

bool CgProjectData::deserializeFromPackageBytes(const QByteArray &pkgBytes, const QString &sourcePath) {
    if (pkgBytes.size() <= 12 || !pkgBytes.startsWith(kN2McgMagic))
        return false;

    const QByteArray uncompressed = qUncompress(pkgBytes.mid(8));
    if (uncompressed.isEmpty())
        return false;

    QDataStream ds(uncompressed);
    ds.setVersion(QDataStream::Qt_6_0);

    quint32 ver = 0;
    QByteArray manifestUtf8;
    QByteArray previewPng;
    quint32 assetCount = 0;

    ds >> ver;
    if (ver < 1 || ver > 10 || ds.status() != QDataStream::Ok)
        return false;

    ds >> manifestUtf8 >> previewPng >> assetCount;
    if (ds.status() != QDataStream::Ok || assetCount > 512)
        return false;

    QMap<QString, QByteArray> loadedAssets;
    for (quint32 i = 0; i < assetCount; ++i) {
        QString key;
        QByteArray raw;
        ds >> key >> raw;
        if (ds.status() != QDataStream::Ok)
            return false;
        if (isSafeRelativeAssetKey(key) && !raw.isEmpty()) {
            loadedAssets.insert(key, raw);
        }
    }

    const QJsonDocument doc = QJsonDocument::fromJson(manifestUtf8);
    if (!doc.isObject())
        return false;

    if (!loadFromManifestJson(doc.object()))
        return false;

    m_packagePath = sourcePath;
    if (!sourcePath.isEmpty() && m_name.trimmed().isEmpty()) {
        m_name = QFileInfo(sourcePath).completeBaseName();
    }

    m_previewImage = QImage();
    if (!previewPng.isEmpty()) {
        m_previewImage.loadFromData(previewPng, "PNG");
    }

    m_embeddedAssets = std::move(loadedAssets);

    const QByteArray pkgHash = QCryptographicHash::hash(pkgBytes, QCryptographicHash::Sha1).toHex().left(14);
    m_cacheDir = QDir(baseCacheRootDir()).filePath(QStringLiteral("pkg_") + QString::fromLatin1(pkgHash));
    ensureCacheExtracted();
    return true;
}

bool CgProjectData::saveToPackage(const QString &packagePath, const QImage &previewImg) {
    if (packagePath.isEmpty())
        return false;

    QString outPath = packagePath;
    if (!outPath.endsWith(QStringLiteral(".n2mcg"), Qt::CaseInsensitive)) {
        outPath += QStringLiteral(".n2mcg");
    }
    if (m_name.trimmed().isEmpty() || m_name == QLatin1String("Empty CG")) {
        m_name = QFileInfo(outPath).completeBaseName();
    }

    const QByteArray bytes = serializeToPackageBytes(previewImg);
    if (bytes.isEmpty())
        return false;

    QDir().mkpath(QFileInfo(outPath).absolutePath());
    QFile f(outPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    const qint64 written = f.write(bytes);
    f.close();
    if (written != bytes.size())
        return false;

    m_packagePath = QFileInfo(outPath).absoluteFilePath();
    return true;
}

bool CgProjectData::loadFromPackage(const QString &packagePath) {
    QFile f(packagePath);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QByteArray raw = f.readAll();
    f.close();
    return deserializeFromPackageBytes(raw, QFileInfo(packagePath).absoluteFilePath());
}

QString CgProjectData::formatDateTimeItem(const CgLayerItem &item) {
    const QString fmt = item.dateTimeFormat.trimmed().isEmpty()
                            ? QStringLiteral("HH:mm:ss")
                            : item.dateTimeFormat.trimmed();
    return QDateTime::currentDateTime().toString(fmt);
}

QString CgProjectData::formatTimerSeconds(int totalSeconds, int timerFormat) {
    const int clamped = std::max(0, totalSeconds);
    if (timerFormat == 1) {
        // HH:mm:ss
        const int hrs = clamped / 3600;
        const int mins = (clamped % 3600) / 60;
        const int secs = clamped % 60;
        return QStringLiteral("%1:%2:%3")
            .arg(hrs, 2, 10, QLatin1Char('0'))
            .arg(mins, 2, 10, QLatin1Char('0'))
            .arg(secs, 2, 10, QLatin1Char('0'));
    }
    if (timerFormat == 2) {
        // mmm:ss (e.g. 90:00+ sports clock)
        const int mins = clamped / 60;
        const int secs = clamped % 60;
        return QStringLiteral("%1:%2")
            .arg(mins, 2, 10, QLatin1Char('0'))
            .arg(secs, 2, 10, QLatin1Char('0'));
    }
    // Default mm:ss
    const int mins = (clamped / 60);
    const int secs = clamped % 60;
    return QStringLiteral("%1:%2")
        .arg(mins, 2, 10, QLatin1Char('0'))
        .arg(secs, 2, 10, QLatin1Char('0'));
}

int CgProjectData::bakedInStopFrame(double fps) const {
    if (m_animPreset == CgAnimPreset::None)
        return 1;
    const double effFps = std::clamp(fps > 0.0 ? fps : 50.0, 15.0, 120.0);
    return std::max(3, static_cast<int>(std::round(effFps * (m_animDurationMs / 1000.0))));
}

int CgProjectData::bakedOutStartFrame(double fps) const {
    return bakedInStopFrame(fps) + 4;
}

int CgProjectData::bakedTotalFrames(double fps) const {
    if (m_animPreset == CgAnimPreset::None)
        return 8;
    const int inF = bakedInStopFrame(fps);
    return inF + 4 + inF + 1;
}

void CgProjectData::applyToCharacter(LCharacter *cg,
                                     const videoFormatProps &vf,
                                     int currentTimerSeconds,
                                     bool parkAtInStop,
                                     bool preservePlayhead) const {
    if (!cg)
        return;

    const int prevFrame = preservePlayhead ? cg->getPlaybackFrame() : -1;
    const bool wasPlaying = preservePlayhead ? cg->isPlaying() : false;

    const videoProps vp = getVideoProps(vf.setVideoFormat);
    // LCharacter allocates m_compFrame hardcoded at 1920x1080 in now2sdk;
    // always render the CG surface at 1920x1080 so Cairo and m_compFrame match 1:1
    const int outW = 1920;
    const int outH = 1080;
    const double outFps = vf.fps > 0.0 ? vf.fps : (vp.fps > 0.0 ? vp.fps : 50.0);

    videoFormatProps cleanVf = vf;
    cleanVf.setVideoFormat = vF::HD1080_50p;
    cleanVf.width = outW;
    cleanVf.height = outH;
    cleanVf.fps = outFps;

    cg->clear();
    m_bakedStatesByItem.clear();
    cg->setVideoFormat(cleanVf);

    if (m_items.empty()) {
        cg->forceUpdate();
        return;
    }

    const double sx = static_cast<double>(outW) / std::max(1, m_refWidth);
    const double sy = static_cast<double>(outH) / std::max(1, m_refHeight);

    const int inStopF = bakedInStopFrame(outFps);
    const int outStartF = bakedOutStartFrame(outFps);
    const int totalF = bakedTotalFrames(outFps);
    const int outSpan = std::max(1, (totalF - 1) - outStartF);

    // Compute group bounding box in output coordinates so Slide transitions move
    // multi-layer straps together as one cohesive broadcast unit
    double groupMinX = outW, groupMinY = outH, groupMaxX = 0.0, groupMaxY = 0.0;
    bool anyVis = false;
    for (const auto &it : m_items) {
        if (!it.visible)
            continue;
        anyVis = true;
        const double ix = it.x * sx;
        const double iy = it.y * sy;
        const double iw = std::max(4.0, it.w * sx);
        const double ih = std::max(4.0, it.h * sy);
        groupMinX = std::min(groupMinX, ix);
        groupMinY = std::min(groupMinY, iy);
        groupMaxX = std::max(groupMaxX, ix + iw);
        groupMaxY = std::max(groupMaxY, iy + ih);
    }
    if (!anyVis) {
        cg->forceUpdate();
        return;
    }

    const double slideDistLeft = groupMaxX + 48.0;
    const double slideDistRight = (outW - groupMinX) + 48.0;
    const double slideDistBottom = (outH - groupMinY) + 48.0;
    const double slideDistTop = groupMaxY + 48.0;

    for (const auto &it : m_items) {
        if (!it.visible)
            continue;

        const std::string sid = it.id.toStdString();
        const double baseX = it.x * sx;
        const double baseY = it.y * sy;
        const int baseW = std::max(4, static_cast<int>(std::lround(it.w * sx)));
        const int baseH = std::max(4, static_cast<int>(std::lround(it.h * sy)));
        const float itemOpacity = std::clamp(it.opacity, 0, 100) / 100.0f;

        std::vector<LCGFrameState> states;
        states.reserve(static_cast<size_t>(totalF));

        for (int f = 0; f < totalF; ++f) {
            double prog = 1.0;
            if (m_animPreset != CgAnimPreset::None) {
                if (f < inStopF) {
                    prog = easeOutCubic(static_cast<double>(f) / std::max(1, inStopF));
                } else if (f > outStartF) {
                    const double outT = static_cast<double>(f - outStartF) / static_cast<double>(outSpan);
                    prog = 1.0 - easeInCubic(outT);
                }
            }

            double dx = 0.0;
            double dy = 0.0;
            float alphaMul = 1.0f;

            switch (m_animPreset) {
            case CgAnimPreset::None:
                if (f >= totalF - 1)
                    alphaMul = 0.0f;
                break;
            case CgAnimPreset::Fade:
                alphaMul = static_cast<float>(prog);
                break;
            case CgAnimPreset::SlideLeft:
                dx = -slideDistLeft * (1.0 - prog);
                alphaMul = (prog <= 0.001) ? 0.0f : 1.0f;
                break;
            case CgAnimPreset::SlideRight:
                dx = slideDistRight * (1.0 - prog);
                alphaMul = (prog <= 0.001) ? 0.0f : 1.0f;
                break;
            case CgAnimPreset::SlideBottom:
                dy = slideDistBottom * (1.0 - prog);
                alphaMul = (prog <= 0.001) ? 0.0f : 1.0f;
                break;
            case CgAnimPreset::SlideTop:
                dy = -slideDistTop * (1.0 - prog);
                alphaMul = (prog <= 0.001) ? 0.0f : 1.0f;
                break;
            }

            LCGFrameState st;
            st.x = static_cast<int>(std::lround(baseX + dx));
            st.y = static_cast<int>(std::lround(baseY + dy));
            st.w = baseW;
            st.h = baseH;
            st.alpha = itemOpacity * alphaMul;
            st.show = (st.alpha > 0.002f);
            states.push_back(st);
        }

        auto populateBoxStyle = [&](auto &p, bool forceBoxFill) {
            const QColor fc(it.fillColor.isEmpty() ? QStringLiteral("#0f172a") : it.fillColor);
            const QColor gc(it.gradientColor2.isEmpty() ? QStringLiteral("#1e3a8a") : it.gradientColor2);
            const QColor bc(it.borderColor.isEmpty() ? QStringLiteral("#38bdf8") : it.borderColor);
            const QColor sc(it.shadowColor.isEmpty() ? QStringLiteral("#000000") : it.shadowColor);

            const bool hasBoxFill = forceBoxFill || (it.bgAlpha > 0);
            p.bgColor = fc.name(QColor::HexArgb).toStdString();
            p.bgAlpha = hasBoxFill ? static_cast<int>(std::round(std::clamp(it.bgAlpha, 0, 100) * 2.55)) : 0;
            if (!hasBoxFill) {
                p.bgType = "None";
            } else if (it.gradientMode == 2) {
                p.bgType = "GradientHorizontal";
                p.bgGradientStartColor = fc.name(QColor::HexArgb).toStdString();
                p.bgGradientEndColor = gc.name(QColor::HexArgb).toStdString();
            } else if (it.gradientMode == 1) {
                p.bgType = "Gradient";
                p.bgGradientStartColor = fc.name(QColor::HexArgb).toStdString();
                p.bgGradientEndColor = gc.name(QColor::HexArgb).toStdString();
            } else {
                p.bgType = "Solid";
            }
            p.bgRadius = std::clamp(static_cast<int>(std::lround(it.radius * sy)), 0, 100);
            p.borderSize = hasBoxFill ? std::max(0, static_cast<int>(std::lround(it.borderWidth * sy))) : 0;
            p.borderColor = bc.name(QColor::HexArgb).toStdString();
            p.borderAlpha = static_cast<int>(std::round(std::clamp(it.borderAlpha, 0, 100) * 2.55));
            p.bgShadowAlpha = hasBoxFill ? static_cast<int>(std::round(std::clamp(it.shadowAlpha, 0, 100) * 2.55)) : 0;
            p.bgShadowOffsetX = static_cast<float>(it.shadowOffsetX * sx);
            p.bgShadowOffsetY = static_cast<float>(it.shadowOffsetY * sy);
            p.bgShadowColor = sc.name(QColor::HexArgb).toStdString();
        };

        auto populateTypography = [&](LCGTextProps &tp, const QString &resolvedText) {
            const QColor tc(it.textColor.isEmpty() ? QStringLiteral("#ffffff") : it.textColor);
            const QColor oc(it.outlineColor.isEmpty() ? QStringLiteral("#000000") : it.outlineColor);
            tp.text = resolvedText.toStdString();
            tp.font = it.fontFamily.isEmpty() ? "Sans Serif" : it.fontFamily.toStdString();
            tp.fontSize = std::max(8, static_cast<int>(std::lround(it.fontSize * sy)));
            tp.color = tc.name(QColor::HexArgb).toStdString();
            tp.textAlpha = tc.alpha();
            tp.autoShrink = it.autoShrink;
            tp.padding = std::max(0, static_cast<int>(std::lround(it.padding * sy)));
            tp.hAlign = it.hAlign.toStdString();
            tp.vAlign = it.vAlign.toStdString();
            tp.outlineSize = std::max(0, static_cast<int>(std::lround(it.outlineWidth * sy)));
            tp.outlineColor = oc.name(QColor::HexArgb).toStdString();
            tp.textShadowAlpha = static_cast<int>(std::round(std::clamp(it.textShadowAlpha, 0, 100) * 2.55));
            tp.textShadowOffsetX = static_cast<float>(it.textShadowOffsetX * sx);
            tp.textShadowOffsetY = static_cast<float>(it.textShadowOffsetY * sy);
            tp.textShadowColor = "#FF000000";
            populateBoxStyle(tp, false);
        };

        const int x0 = states[0].x;
        const int y0 = states[0].y;

        m_bakedStatesByItem[sid] = states;

        switch (it.type) {
        case CgItemType::Box: {
            LCGRectProps rp;
            populateBoxStyle(rp, true);
            std::vector<LCGRectProps> vec(static_cast<size_t>(totalF), rp);
            cg->addItem(sid, x0, y0, baseW, baseH, rp);
            cg->setItemBakedFrames(sid, states, vec);
            break;
        }
        case CgItemType::Text:
        case CgItemType::DateTime:
        case CgItemType::Timer: {
            QString resolved = it.text;
            if (it.type == CgItemType::DateTime) {
                resolved = formatDateTimeItem(it);
            } else if (it.type == CgItemType::Timer) {
                resolved = formatTimerSeconds(currentTimerSeconds, it.timerFormat);
            }
            LCGTextProps tp;
            populateTypography(tp, resolved);
            std::vector<LCGTextProps> vec(static_cast<size_t>(totalF), tp);
            cg->addItem(sid, x0, y0, baseW, baseH, tp);
            cg->setItemBakedFrames(sid, states, vec);
            break;
        }
        case CgItemType::Crawl: {
            LCGCrawlProps cp;
            populateTypography(cp, it.text);
            cp.textMove = "Horizontal";
            cp.textSpeed = std::clamp(it.crawlSpeed, -5.0f, 5.0f);
            cp.textSeparator = it.crawlSeparator.isEmpty() ? "   •   " : it.crawlSeparator.toStdString();
            cp.separatorPadding = std::max(6, static_cast<int>(std::lround(14.0 * sx)));
            std::vector<LCGCrawlProps> vec(static_cast<size_t>(totalF), cp);
            cg->addItem(sid, x0, y0, baseW, baseH, cp);
            cg->setItemBakedFrames(sid, states, vec);
            break;
        }
        case CgItemType::Image: {
            QString imgPath = it.runtimeFilePath;
            if ((imgPath.isEmpty() || !QFileInfo::exists(imgPath)) && !it.assetKey.isEmpty()) {
                imgPath = resolveAssetRuntimePath(it.assetKey);
            }
            LCGImageProps ip;
            ip.path = imgPath.toStdString();
            ip.aspectLock = it.aspectLock;
            ip.stretchMode = it.aspectLock ? 1 : 0;
            populateBoxStyle(ip, false);
            // LCharacter multiplies image alpha by (ip.bgAlpha / 255.0); keep bgType="None" and bgAlpha=255
            if (it.bgAlpha <= 0) {
                ip.bgType = "None";
                ip.bgAlpha = 255;
            }
            std::vector<LCGImageProps> vec(static_cast<size_t>(totalF), ip);
            cg->addItem(sid, x0, y0, baseW, baseH, ip);
            cg->setItemBakedFrames(sid, states, vec);
            break;
        }
        }
    }

    cg->setPlaybackSequence(totalF, inStopF, outStartF, -1, false);
    if (parkAtInStop) {
        cg->seekPlayback(inStopF);
    } else if (preservePlayhead && prevFrame >= 0) {
        cg->seekPlayback(std::clamp(prevFrame, 0, std::max(0, totalF - 1)));
        if (wasPlaying) {
            cg->startPlayback();
        }
    } else {
        cg->seekPlayback(inStopF);
    }
    cg->forceUpdate();
}

bool CgProjectData::updateLiveTextInCharacter(LCharacter *cg, const QString &itemId, const QString &newText) const {
    if (!cg || itemId.isEmpty())
        return false;

    const std::string sid = itemId.toStdString();
    const std::string sText = newText.toStdString();
    if (LCGItem *base = cg->getItem(sid)) {
        if (auto *ti = dynamic_cast<LCGTextItem *>(base)) {
            if (ti->props.text == sText)
                return false;
            LCGTextProps propsCopy = ti->props;
            propsCopy.text = sText;
            cg->updateItem(sid, static_cast<int>(ti->x), static_cast<int>(ti->y),
                           ti->w, ti->h, ti->alpha, ti->show, propsCopy);
            auto stIt = m_bakedStatesByItem.find(sid);
            if (!ti->bakedProps.empty() && stIt != m_bakedStatesByItem.end() && !stIt->second.empty()) {
                std::vector<LCGTextProps> bakedCopy = ti->bakedProps;
                for (auto &bp : bakedCopy) {
                    bp.text = sText;
                }
                cg->setItemBakedFrames(sid, stIt->second, bakedCopy);
            }
            cg->forceUpdate();
            return true;
        }
        if (auto *cr = dynamic_cast<LCGCrawlItem *>(base)) {
            if (cr->crawlProps.text == sText)
                return false;
            LCGCrawlProps propsCopy = cr->crawlProps;
            propsCopy.text = sText;
            cg->updateItem(sid, static_cast<int>(cr->x), static_cast<int>(cr->y),
                           cr->w, cr->h, cr->alpha, cr->show, propsCopy);
            auto stIt = m_bakedStatesByItem.find(sid);
            if (!cr->bakedProps.empty() && stIt != m_bakedStatesByItem.end() && !stIt->second.empty()) {
                std::vector<LCGCrawlProps> bakedCopy = cr->bakedProps;
                for (auto &bp : bakedCopy) {
                    bp.text = sText;
                }
                cg->setItemBakedFrames(sid, stIt->second, bakedCopy);
            }
            cg->forceUpdate();
            return true;
        }
    }
    return false;
}

std::vector<CgTemplateEntry> CgProjectData::scanPackages() {
    std::vector<CgTemplateEntry> results;
    QSet<QString> seenAbs;

    QStringList roots;
    const QString appDir = QCoreApplication::applicationDirPath();
    if (!appDir.isEmpty()) {
        roots << QDir(appDir).filePath(QStringLiteral("templates/cg"));
        roots << QDir(appDir).filePath(QStringLiteral("../Resources/templates/cg"));
        roots << QDir(appDir).filePath(QStringLiteral("../share/now2mix/templates/cg"));
        roots << QDir(appDir).filePath(QStringLiteral("../templates/cg"));
    }
    roots << QDir::current().filePath(QStringLiteral("templates/cg"));

    const QString userDocs = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (!userDocs.isEmpty()) {
        roots << QDir(userDocs).filePath(QStringLiteral("cg_packages"));
    }

    for (const QString &r : roots) {
        QDir dir(r);
        if (!dir.exists())
            continue;
        QDirIterator it(dir.absolutePath(),
                        QStringList{QStringLiteral("*.n2mcg")},
                        QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString p = QFileInfo(it.next()).absoluteFilePath();
            if (seenAbs.contains(p.toLower()))
                continue;
            seenAbs.insert(p.toLower());

            CgProjectData probe;
            if (probe.loadFromPackage(p)) {
                CgTemplateEntry e;
                e.name = probe.name().isEmpty() ? QFileInfo(p).completeBaseName() : probe.name();
                e.packagePath = p;
                e.previewImage = probe.previewImage();
                results.push_back(std::move(e));
            }
        }
    }

    std::sort(results.begin(), results.end(), [](const CgTemplateEntry &a, const CgTemplateEntry &b) {
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    return results;
}

CgProjectData CgProjectData::fromGfxSequence(const GfxSequenceData &gfx) {
    CgProjectData out;
    out.clear();
    out.setName(gfx.name().isEmpty() ? QStringLiteral("GFX") : gfx.name());
    out.setRefCanvasSize(1920, 1080);
    out.setAnimDurationMs(550);

    const QJsonObject root = gfx.rawJson();
    const QJsonArray itemsArr = root.value(QStringLiteral("items")).toArray();

    CgAnimPreset detectedPreset = CgAnimPreset::SlideLeft;
    bool detectedDir = false;
    for (const QJsonValue &iv : itemsArr) {
        const QJsonObject io = iv.toObject();
        const QJsonObject br = io.value(QStringLiteral("baseRect")).toObject();
        const double bx = br.value(QStringLiteral("x")).toDouble(0.0);
        const double by = br.value(QStringLiteral("y")).toDouble(0.0);
        const QJsonArray tracks = io.value(QStringLiteral("tracks")).toArray();
        for (const QJsonValue &tv : tracks) {
            const QJsonObject to = tv.toObject();
            const int ttype = to.value(QStringLiteral("type")).toInt(-1);
            const QJsonArray kfs = to.value(QStringLiteral("keyframes")).toArray();
            if (kfs.isEmpty())
                continue;
            const double firstVal = kfs.first().toObject().value(QStringLiteral("value")).toDouble(0.0);
            if (ttype == 0 && std::abs(firstVal - bx) > 1.0) {
                detectedPreset = (firstVal < bx) ? CgAnimPreset::SlideLeft : CgAnimPreset::SlideRight;
                detectedDir = true;
                break;
            }
            if (ttype == 1 && std::abs(firstVal - by) > 1.0) {
                detectedPreset = (firstVal > by) ? CgAnimPreset::SlideBottom : CgAnimPreset::SlideTop;
                detectedDir = true;
                break;
            }
            if (ttype == 4 && !detectedDir) {
                detectedPreset = CgAnimPreset::Fade;
            }
        }
        if (detectedDir)
            break;
    }
    out.setAnimPreset(detectedPreset);

    const QFileInfo gfxFi(gfx.filePath());
    const QDir gfxDir = gfxFi.dir();

    for (const QJsonValue &iv : itemsArr) {
        const QJsonObject io = iv.toObject();
        const QString tstr = io.value(QStringLiteral("typeStr")).toString();

        CgLayerItem it;
        if (tstr == QLatin1String("Box")) {
            it.type = CgItemType::Box;
        } else if (tstr == QLatin1String("Circle")) {
            it.type = CgItemType::Box;
        } else if (tstr == QLatin1String("Text")) {
            it.type = CgItemType::Text;
        } else if (tstr == QLatin1String("Crawl")) {
            it.type = CgItemType::Crawl;
        } else if (tstr == QLatin1String("Image")) {
            it.type = CgItemType::Image;
        } else {
            continue;
        }

        const QString rawId = io.value(QStringLiteral("id")).toString();
        it.id = rawId.isEmpty() ? out.nextItemId() : rawId;
        it.name = io.value(QStringLiteral("name")).toString(it.id);
        it.visible = true;
        it.opacity = 100;

        const QJsonObject br = io.value(QStringLiteral("baseRect")).toObject();
        it.x = static_cast<float>(br.value(QStringLiteral("x")).toDouble(120.0));
        it.y = static_cast<float>(br.value(QStringLiteral("y")).toDouble(860.0));
        it.w = static_cast<float>(br.value(QStringLiteral("w")).toDouble(600.0));
        it.h = static_cast<float>(br.value(QStringLiteral("h")).toDouble(80.0));

        if (it.type == CgItemType::Box) {
            it.fillColor = io.value(QStringLiteral("fillColor")).toString(QStringLiteral("#0f172a"));
            it.bgAlpha = io.value(QStringLiteral("bgAlpha")).toInt(100);
            const QJsonValue bgGradVal = io.value(QStringLiteral("bgGradient"));
            it.gradientMode = bgGradVal.isBool() ? (bgGradVal.toBool() ? 1 : 0) : bgGradVal.toInt(0);
            it.gradientColor2 = io.value(QStringLiteral("bgGradientColor2")).toString(QStringLiteral("#000000"));
            if (tstr == QLatin1String("Circle")) {
                it.radius = std::max(1, static_cast<int>(std::min(it.w, it.h) * 0.5f));
            } else {
                it.radius = io.value(QStringLiteral("bgRadius")).toInt(0);
            }
            it.borderWidth = io.value(QStringLiteral("borderWidth")).toInt(0);
            it.borderColor = io.value(QStringLiteral("borderColor")).toString(QStringLiteral("#ffffff"));
            it.borderAlpha = io.value(QStringLiteral("borderAlpha")).toInt(100);
            it.shadowAlpha = io.value(QStringLiteral("bgShadowAlpha")).toInt(0);
            it.shadowOffsetX = static_cast<float>(io.value(QStringLiteral("bgShadowOffsetX")).toDouble(0.0));
            it.shadowOffsetY = static_cast<float>(io.value(QStringLiteral("bgShadowOffsetY")).toDouble(0.0));
            it.shadowColor = io.value(QStringLiteral("bgShadowColor")).toString(QStringLiteral("#000000"));
        } else if (it.type == CgItemType::Text || it.type == CgItemType::Crawl) {
            it.text = io.value(QStringLiteral("textContent")).toString();
            QString fam = io.value(QStringLiteral("font")).toString(QStringLiteral("Sans Serif"));
            if (fam.compare(QLatin1String("Sans Serif"), Qt::CaseInsensitive) == 0 ||
                fam.compare(QLatin1String("Arial"), Qt::CaseInsensitive) == 0) {
                fam = QFontInfo(QFont(QStringLiteral("Sans Serif"))).family();
            }
            it.fontFamily = fam;
            it.fontSize = io.value(QStringLiteral("fontSize")).toInt(28);
            it.textColor = io.value(QStringLiteral("textColor")).toString(QStringLiteral("#ffffff"));
            it.hAlign = io.value(QStringLiteral("hAlign")).toString(QStringLiteral("Left"));
            it.vAlign = io.value(QStringLiteral("vAlign")).toString(QStringLiteral("Center"));
            it.padding = io.value(QStringLiteral("padding")).toInt(10);
            it.autoShrink = io.value(QStringLiteral("autoShrink")).toBool(true);
            it.outlineWidth = io.value(QStringLiteral("textBorderWidth")).toInt(0);
            it.outlineColor = io.value(QStringLiteral("textBorderColor")).toString(QStringLiteral("#000000"));
            it.textShadowAlpha = io.value(QStringLiteral("textShadowAlpha")).toInt(0);
            it.textShadowOffsetX = static_cast<float>(io.value(QStringLiteral("textShadowOffsetX")).toDouble(1.0));
            it.textShadowOffsetY = static_cast<float>(io.value(QStringLiteral("textShadowOffsetY")).toDouble(2.0));
            it.fillColor = io.value(QStringLiteral("bgColor")).toString(QStringLiteral("transparent"));
            it.bgAlpha = io.value(QStringLiteral("bgAlpha")).toInt(0);
            it.radius = io.value(QStringLiteral("bgRadius")).toInt(0);
            if (it.type == CgItemType::Crawl) {
                it.crawlSeparator = io.value(QStringLiteral("textSeparator")).toString(QStringLiteral("   •   "));
            }
        } else if (it.type == CgItemType::Image) {
            const QString rawPath = io.value(QStringLiteral("filePath")).toString();
            QString resolved = rawPath;
            if (!rawPath.isEmpty() && !QFileInfo(rawPath).isAbsolute() && !gfx.filePath().isEmpty()) {
                const QString cand = gfxDir.filePath(rawPath);
                if (QFileInfo::exists(cand))
                    resolved = QFileInfo(cand).absoluteFilePath();
            }
            if (!resolved.isEmpty() && QFileInfo::exists(resolved)) {
                it.assetKey = out.importImageAsset(resolved);
                it.runtimeFilePath = out.resolveAssetRuntimePath(it.assetKey);
            }
            it.aspectLock = io.value(QStringLiteral("aspectLock")).toBool(true);
        }

        out.items().push_back(std::move(it));
    }

    return out;
}

QJsonObject CgProjectData::toGfxSequenceJson() const {
    const int inF = std::clamp(static_cast<int>(std::round(m_animDurationMs * 30.0 / 1000.0)), 6, 26);
    const int outStart = 60;
    const int outEnd = std::min(88, outStart + inF);

    auto makeKf = [](int frame, double val) {
        QJsonObject o;
        o[QStringLiteral("frame")] = frame;
        o[QStringLiteral("value")] = val;
        return o;
    };
    auto makeTrack = [](int typeId, const QJsonArray &kfs) {
        QJsonObject o;
        o[QStringLiteral("type")] = typeId;
        o[QStringLiteral("keyframes")] = kfs;
        return o;
    };

    QJsonArray itemsArr;
    for (const auto &it : m_items) {
        if (!it.visible)
            continue;

        QJsonObject io;
        io[QStringLiteral("id")] = it.id;
        io[QStringLiteral("name")] = it.name;
        io[QStringLiteral("startFrame")] = 0;
        io[QStringLiteral("endFrame")] = 90;
        io[QStringLiteral("rotation")] = 0.0;
        io[QStringLiteral("anchorX")] = 0.5;
        io[QStringLiteral("anchorY")] = 0.5;

        QJsonObject br;
        br[QStringLiteral("x")] = it.x;
        br[QStringLiteral("y")] = it.y;
        br[QStringLiteral("w")] = it.w;
        br[QStringLiteral("h")] = it.h;
        io[QStringLiteral("baseRect")] = br;

        if (it.type == CgItemType::Box) {
            io[QStringLiteral("typeStr")] = QStringLiteral("Box");
            io[QStringLiteral("fillColor")] = it.fillColor;
            io[QStringLiteral("bgGradient")] = it.gradientMode;
            io[QStringLiteral("bgGradientColor2")] = it.gradientColor2;
            io[QStringLiteral("bgAlpha")] = it.bgAlpha;
            io[QStringLiteral("bgRadius")] = it.radius;
            io[QStringLiteral("borderWidth")] = it.borderWidth;
            io[QStringLiteral("borderColor")] = it.borderColor;
            io[QStringLiteral("borderAlpha")] = it.borderAlpha;
            io[QStringLiteral("bgShadowOffsetX")] = it.shadowOffsetX;
            io[QStringLiteral("bgShadowOffsetY")] = it.shadowOffsetY;
            io[QStringLiteral("bgShadowAlpha")] = it.shadowAlpha;
            io[QStringLiteral("bgShadowColor")] = it.shadowColor;
        } else if (it.type == CgItemType::Crawl) {
            io[QStringLiteral("typeStr")] = QStringLiteral("Crawl");
            io[QStringLiteral("textContent")] = it.text;
            io[QStringLiteral("font")] = it.fontFamily;
            io[QStringLiteral("fontSize")] = it.fontSize;
            io[QStringLiteral("textColor")] = it.textColor;
            io[QStringLiteral("hAlign")] = it.hAlign;
            io[QStringLiteral("vAlign")] = it.vAlign;
            io[QStringLiteral("padding")] = it.padding;
            io[QStringLiteral("autoShrink")] = it.autoShrink;
            io[QStringLiteral("textBorderWidth")] = it.outlineWidth;
            io[QStringLiteral("textBorderColor")] = it.outlineColor;
            io[QStringLiteral("bgColor")] = it.fillColor;
            io[QStringLiteral("bgAlpha")] = it.bgAlpha;
            io[QStringLiteral("bgRadius")] = it.radius;
            io[QStringLiteral("textShadowOffsetX")] = it.textShadowOffsetX;
            io[QStringLiteral("textShadowOffsetY")] = it.textShadowOffsetY;
            io[QStringLiteral("textShadowAlpha")] = it.textShadowAlpha;
            io[QStringLiteral("textShadowColor")] = QStringLiteral("#000000");
            io[QStringLiteral("textMove")] = (it.crawlSpeed >= 0.0f) ? QStringLiteral("Right") : QStringLiteral("Left");
            io[QStringLiteral("textSpeed")] = static_cast<double>(std::abs(it.crawlSpeed) * 50.0f);
            io[QStringLiteral("textSeparator")] = it.crawlSeparator;
        } else if (it.type == CgItemType::Image) {
            io[QStringLiteral("typeStr")] = QStringLiteral("Image");
            const QString resolved = !it.runtimeFilePath.isEmpty() ? it.runtimeFilePath : resolveAssetRuntimePath(it.assetKey);
            io[QStringLiteral("filePath")] = resolved;
            io[QStringLiteral("aspectLock")] = it.aspectLock;
        } else {
            io[QStringLiteral("typeStr")] = QStringLiteral("Text");
            QString txt = it.text;
            if (it.type == CgItemType::DateTime) {
                txt = formatDateTimeItem(it);
            } else if (it.type == CgItemType::Timer) {
                txt = formatTimerSeconds(it.timerInitialSec, it.timerFormat);
            }
            io[QStringLiteral("textContent")] = txt;
            io[QStringLiteral("font")] = it.fontFamily;
            io[QStringLiteral("fontSize")] = it.fontSize;
            io[QStringLiteral("textColor")] = it.textColor;
            io[QStringLiteral("hAlign")] = it.hAlign;
            io[QStringLiteral("vAlign")] = it.vAlign;
            io[QStringLiteral("padding")] = it.padding;
            io[QStringLiteral("autoShrink")] = it.autoShrink;
            io[QStringLiteral("textBorderWidth")] = it.outlineWidth;
            io[QStringLiteral("textBorderColor")] = it.outlineColor;
            io[QStringLiteral("bgColor")] = it.fillColor;
            io[QStringLiteral("bgAlpha")] = it.bgAlpha;
            io[QStringLiteral("bgRadius")] = it.radius;
            io[QStringLiteral("textShadowOffsetX")] = it.textShadowOffsetX;
            io[QStringLiteral("textShadowOffsetY")] = it.textShadowOffsetY;
            io[QStringLiteral("textShadowAlpha")] = it.textShadowAlpha;
            io[QStringLiteral("textShadowColor")] = QStringLiteral("#000000");
        }

        const double maxOp = std::clamp(it.opacity / 100.0, 0.0, 1.0);
        QJsonArray tracks;
        if (m_animPreset == CgAnimPreset::SlideLeft) {
            const double offX = static_cast<double>(it.x) - std::max<double>(it.w + 160.0, 400.0);
            tracks.append(makeTrack(0, QJsonArray{makeKf(0, offX), makeKf(inF, it.x), makeKf(outStart, it.x), makeKf(outEnd, offX)}));
            tracks.append(makeTrack(4, QJsonArray{makeKf(0, 0.0), makeKf(std::min(6, inF), maxOp), makeKf(outStart, maxOp), makeKf(outEnd, 0.0)}));
        } else if (m_animPreset == CgAnimPreset::SlideRight) {
            const double offX = static_cast<double>(it.x) + std::max<double>(1920.0 - it.x + 120.0, 400.0);
            tracks.append(makeTrack(0, QJsonArray{makeKf(0, offX), makeKf(inF, it.x), makeKf(outStart, it.x), makeKf(outEnd, offX)}));
            tracks.append(makeTrack(4, QJsonArray{makeKf(0, 0.0), makeKf(std::min(6, inF), maxOp), makeKf(outStart, maxOp), makeKf(outEnd, 0.0)}));
        } else if (m_animPreset == CgAnimPreset::SlideBottom) {
            const double offY = static_cast<double>(it.y) + std::max<double>(1080.0 - it.y + 80.0, 200.0);
            tracks.append(makeTrack(1, QJsonArray{makeKf(0, offY), makeKf(inF, it.y), makeKf(outStart, it.y), makeKf(outEnd, offY)}));
            tracks.append(makeTrack(4, QJsonArray{makeKf(0, 0.0), makeKf(std::min(6, inF), maxOp), makeKf(outStart, maxOp), makeKf(outEnd, 0.0)}));
        } else if (m_animPreset == CgAnimPreset::SlideTop) {
            const double offY = static_cast<double>(it.y) - std::max<double>(it.h + 160.0, 200.0);
            tracks.append(makeTrack(1, QJsonArray{makeKf(0, offY), makeKf(inF, it.y), makeKf(outStart, it.y), makeKf(outEnd, offY)}));
            tracks.append(makeTrack(4, QJsonArray{makeKf(0, 0.0), makeKf(std::min(6, inF), maxOp), makeKf(outStart, maxOp), makeKf(outEnd, 0.0)}));
        } else if (m_animPreset == CgAnimPreset::Fade) {
            tracks.append(makeTrack(4, QJsonArray{makeKf(0, 0.0), makeKf(inF, maxOp), makeKf(outStart, maxOp), makeKf(outEnd, 0.0)}));
        } else {
            tracks.append(makeTrack(4, QJsonArray{makeKf(0, maxOp), makeKf(90, maxOp)}));
        }
        io[QStringLiteral("tracks")] = tracks;

        itemsArr.append(io);
    }

    QJsonObject root;
    root[QStringLiteral("name")] = m_name;
    root[QStringLiteral("fps")] = 30.0;
    root[QStringLiteral("totalFrames")] = 90;
    root[QStringLiteral("inStopFrame")] = 30;
    root[QStringLiteral("outStartFrame")] = 60;
    root[QStringLiteral("hasLoop")] = false;
    root[QStringLiteral("loopFrame")] = 0;
    root[QStringLiteral("items")] = itemsArr;
    return root;
}
