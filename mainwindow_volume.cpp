// mainwindow_volume.cpp - MainWindow: IL VOLUME DELLA SCENA. Il bersaglio
// Volume del Renderer (nelle scene R3, H3 e S3), accanto a Background: col Volume
// scelto il checkbox Texture lo accende, i colori sono i suoi, la Library da'
// le texture di Textures > Volumes, il dock Script ne mostra il codice, e al
// posto della forma dello sfondo ci sono i suoi cursori Scale, Reach, Density
// e Quality. Scelte dell'utente, 2026-12-05; H3 e S3 dal 2026-12-06 (il gas si
// disegna da dentro e da fuori). Il disegno e' in glwidget_volume.cpp.
// Parte della classe MainWindow divisa per argomento (mainwindow_p.h).
#include "mainwindow_p.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QVBoxLayout>
#include <cmath>

namespace {

// I CURSORI. Scale e Density logaritmici, da un decimo a dieci volte (al
// centro 1); Reach logaritmico da 2 a 200 unita' della scena; Quality a livelli.
constexpr int kLogSliderMax = 200;

float tenfoldFromSlider(int v) { return std::pow(10.0f, float(v - kLogSliderMax / 2) / float(kLogSliderMax / 2)); }
int sliderFromTenfold(float x)
{
    return std::clamp(qRound(kLogSliderMax / 2 + kLogSliderMax / 2 * std::log10(std::max(x, 1e-3f))), 0, kLogSliderMax);
}
constexpr float kReachMin = 2.0f;
constexpr float kReachMax = 200.0f;
float reachFromSlider(int v) { return kReachMin * std::pow(kReachMax / kReachMin, float(v) / float(kLogSliderMax)); }
int sliderFromReach(float r)
{
    return std::clamp(qRound(kLogSliderMax * std::log(std::max(r, kReachMin) / kReachMin) / std::log(kReachMax / kReachMin)),
                      0, kLogSliderMax);
}

QString twoDecimals(float x) { return QString::number(double(x), 'f', 2); }

} // namespace

bool MainWindow::volumeTargetAvailable() const
{
    return m_sceneSpace == SceneSpace::Space3D || sceneSpaceCurved();
}

void MainWindow::setupVolumeControls()
{
    // IL RADIO, accanto a Background e nel suo gruppo esclusivo.
    m_radioVolume = new QRadioButton(QStringLiteral("Volume"), ui->panelBackgroundTarget);
    m_radioVolume->setObjectName(QStringLiteral("radioVolume"));
    m_radioVolume->setToolTip(QStringLiteral(
        "The volume of the scene: glowing gas and dust that fill the space of an R³, H³ or S³ scene. The objects "
        "sit inside it: the gas between the camera and an object veils it. In H³ and S³ it shows from inside "
        "and, in the views from outside, inside the model. Its texture comes from Library > Textures > Volumes: picking "
        "one there selects Volume by itself, and another kind of texture goes back to the target you had. The "
        "colours, the Texture checkbox and the Script dock act on it."));
    ui->horizontalLayoutBackgroundTarget->addWidget(m_radioVolume);
    m_bgTargetGroup->addButton(m_radioVolume);
    m_radioVolume->setVisible(false);

    // I CURSORI, al posto della forma dello sfondo: etichetta, cursore, valore.
    m_volumePanel = new QWidget(ui->panelBackgroundControls);
    m_volumePanel->setObjectName(QStringLiteral("panelVolume"));
    auto *lay = new QVBoxLayout(m_volumePanel);
    lay->setContentsMargins(0, 0, 0, 0);
    QList<QLabel *> names;
    const auto row = [&](const QString &text, const QString &tip, QSlider *&slider, QLabel *&value) {
        auto *w = new QWidget(m_volumePanel);
        auto *h = new QHBoxLayout(w);
        h->setContentsMargins(0, 0, 0, 0);
        auto *name = new QLabel(text, w);
        names << name;
        h->addWidget(name);
        slider = new QSlider(Qt::Horizontal, w);
        slider->setRange(0, kLogSliderMax);
        slider->setPageStep(10);
        slider->setMinimumHeight(UiStyleManager::kSliderMinHeight);
        h->addWidget(slider, 1);
        value = new QLabel(w);
        value->setMinimumWidth(value->fontMetrics().horizontalAdvance(QStringLiteral("000.00")));
        value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        h->addWidget(value);
        w->setToolTip(tip);
        lay->addWidget(w);
    };
    row(QStringLiteral("Scale"),
        QStringLiteral("The size of the clouds and of everything the volume holds, from a tenth to ten times "
                       "its own."),
        m_volumeScaleSlider, m_volumeScaleLabel);
    row(QStringLiteral("Reach"),
        QStringLiteral("How far from the camera the gas goes, in scene units, from 2 to 200. Beyond it fades "
                       "away and the background shows. In S³ at most one turn around the space."),
        m_volumeReachSlider, m_volumeReachLabel);
    row(QStringLiteral("Density"),
        QStringLiteral("Thinner or thicker gas, from a tenth to ten times: how much it glows, and how much it "
                       "veils the objects and the background."),
        m_volumeDensitySlider, m_volumeDensityLabel);
    row(QStringLiteral("Quality"),
        QStringLiteral("How fine the gas is computed: higher is sharper and costs more. On phones it starts "
                       "lower."),
        m_volumeQualitySlider, m_volumeQualityLabel);
    m_volumeQualitySlider->setRange(1, GLWidget::kVolumeQualityMax);
    m_volumeQualitySlider->setPageStep(1);
    int width = 0;
    for (QLabel *l : std::as_const(names)) {
        l->ensurePolished();
        width = qMax(width, l->sizeHint().width());
    }
    for (QLabel *l : std::as_const(names)) l->setMinimumWidth(width);
    const int lockIndex = ui->verticalLayoutBgControls->indexOf(ui->panelBgLock);
    ui->verticalLayoutBgControls->insertWidget(lockIndex + 1, m_volumePanel);
    m_volumePanel->setVisible(false);

    // Ogni cursore scrive la scena e il motore; il valore nell'etichetta.
    connect(m_volumeScaleSlider, &QSlider::valueChanged, this, [this](int v) {
        m_scene.volumeScale = tenfoldFromSlider(v);
        if (ui->glWidget) ui->glWidget->setVolumeScale(m_scene.volumeScale);
        m_volumeScaleLabel->setText(twoDecimals(m_scene.volumeScale));
    });
    connect(m_volumeReachSlider, &QSlider::valueChanged, this, [this](int v) {
        m_scene.volumeReach = reachFromSlider(v);
        if (ui->glWidget) ui->glWidget->setVolumeReach(m_scene.volumeReach);
        m_volumeReachLabel->setText(QString::number(double(m_scene.volumeReach), 'f', 1));
    });
    connect(m_volumeDensitySlider, &QSlider::valueChanged, this, [this](int v) {
        m_scene.volumeDensity = tenfoldFromSlider(v);
        if (ui->glWidget) ui->glWidget->setVolumeDensity(m_scene.volumeDensity);
        m_volumeDensityLabel->setText(twoDecimals(m_scene.volumeDensity));
    });
    connect(m_volumeQualitySlider, &QSlider::valueChanged, this, [this](int v) {
        m_scene.volumeQuality = v;
        if (ui->glWidget) ui->glWidget->setVolumeTilePixels(GLWidget::volumeTileForQuality(v));
        m_volumeQualityLabel->setText(QString::number(v));
    });
    refreshVolumeControls();
}

void MainWindow::refreshVolumeControls()
{
    if (!m_volumeScaleSlider) return;
    const int quality = m_scene.volumeQuality > 0 ? m_scene.volumeQuality : GLWidget::defaultVolumeQuality();
    {
        const QSignalBlocker b1(m_volumeScaleSlider), b2(m_volumeReachSlider), b3(m_volumeDensitySlider),
                             b4(m_volumeQualitySlider);
        m_volumeScaleSlider->setValue(sliderFromTenfold(m_scene.volumeScale));
        m_volumeReachSlider->setValue(sliderFromReach(m_scene.volumeReach));
        m_volumeDensitySlider->setValue(sliderFromTenfold(m_scene.volumeDensity));
        m_volumeQualitySlider->setValue(quality);
    }
    m_volumeScaleLabel->setText(twoDecimals(m_scene.volumeScale));
    m_volumeReachLabel->setText(QString::number(double(m_scene.volumeReach), 'f', 1));
    m_volumeDensityLabel->setText(twoDecimals(m_scene.volumeDensity));
    m_volumeQualityLabel->setText(QString::number(quality));
    // Il pannello al posto della forma dello sfondo, col bersaglio Volume.
    m_volumePanel->setVisible(editingVolume());
    if (ui->panelBgLock) ui->panelBgLock->setVisible(!editingVolume());
}

void MainWindow::refreshVolumeTargetAvailability()
{
    if (!m_radioVolume) return;
    const bool available = volumeTargetAvailable();
    m_radioVolume->setVisible(available);
    // Fuori dalle scene R3, H3 e S3 (nel 4D) col bersaglio Volume: il dock
    // torna sullo sfondo (il volume resta nella scena, e si rivede tornando).
    if (!available && editingVolume() && ui->radioBackground) ui->radioBackground->click();
}

QAbstractButton *MainWindow::radioForTarget(EditTarget target) const
{
    switch (target) {
    case EditTarget::Background: return ui->radioBackground;
    case EditTarget::Border: return ui->radioBorder;
    case EditTarget::Volume: return m_radioVolume;
    case EditTarget::Surface: break;
    }
    return ui->radioSurface;
}

bool MainWindow::retargetForTexture(const LibraryItem &data)
{
    // Una texture Volumes: il Volume, se la scena lo ha (fuori da R3, H3 e
    // S3 la rifiuta refuseIncompatibleTexture, dicendo dove andare).
    if (data.isVolume) {
        if (editingVolume() || !volumeTargetAvailable() || !m_radioVolume) return false;
        m_radioVolume->click();
        return true;
    }
    if (!editingVolume()) return false;
    // Un'altra texture col Volume: il bersaglio di prima. Una texture di ray
    // marching non va su sfondo o bordo: la superficie. Sull'ambiente, che
    // non ha superficie (radio spenti), lo sfondo.
    EditTarget to = m_targetBeforeVolume == EditTarget::Volume ? EditTarget::Surface : m_targetBeforeVolume;
    if (!data.isImage && data.isImplicitMode && to != EditTarget::Surface) to = EditTarget::Surface;
    QAbstractButton *radio = radioForTarget(to);
    if (!radio || !radio->isEnabled()) radio = ui->radioBackground;
    if (!radio) return false;
    radio->click();
    return true;
}

void MainWindow::enterVolumeTarget()
{
    setEditTarget(EditTarget::Volume);
    refreshTextureCheckbox();
    updateTextureUIState(targetTextureOn());
    onColorTargetChanged();
    updateRenderState();
    updateFlatPreviewButton();
    updateScriptButtonText();
    syncTextureTreeSelection();
    refreshVolumeControls();
}

bool MainWindow::volumeWantsClock() const
{
    return !m_masterStopped && !m_userStoppedVolumeClock && m_scene.volumeEnabled
           && hasTimeVariable(m_scene.volumeCode);
}

bool MainWindow::volumeHasContent() const
{
    return m_scene.volumeEnabled || !m_scene.volumeCode.trimmed().isEmpty()
           || !m_scene.volumeScriptText.trimmed().isEmpty();
}

void MainWindow::syncVolumeToEngine()
{
    GLWidget *gl = ui->glWidget;
    if (!gl) return;
    gl->setVolumeCode(m_scene.volumeCode);
    gl->setVolumeColors(m_scene.volumeCol1, m_scene.volumeCol2);
    gl->setVolumeScale(m_scene.volumeScale);
    gl->setVolumeReach(m_scene.volumeReach);
    gl->setVolumeDensity(m_scene.volumeDensity);
    gl->setVolumeTilePixels(GLWidget::volumeTileForQuality(
        m_scene.volumeQuality > 0 ? m_scene.volumeQuality : GLWidget::defaultVolumeQuality()));
    gl->setVolumeEnabled(m_scene.volumeEnabled);
    gl->setVolumeAnimating(volumeWantsClock());
    refreshVolumeControls();
}

void MainWindow::onVolumeCheckboxToggled(bool checked)
{
    m_scene.volumeEnabled = checked;
    // Acceso senza codice: quello di prova del motore (glwidget_volume.cpp).
    syncVolumeToEngine();
    refreshTextureCheckbox();
    updateTextureUIState(targetTextureOn());
    onColorTargetChanged();
    refreshConstants();
    updateMasterButtonState();
    updateScriptButtonText();
    syncTextureTreeSelection();
}

void MainWindow::applyVolumeScript(const QString &code)
{
    GLWidget *gl = ui->glWidget;
    if (!gl) return;
    QString error;
    if (!gl->validateVolumeCode(code, &error)) {
        showShaderError(QStringLiteral("Syntax Error (Volume Texture)"), error);
        return;
    }
    // Scritto a mano: non e' piu' la voce della Library da cui veniva.
    if (TextureCode::cleanForComparison(code) != TextureCode::cleanForComparison(m_scene.volumeCode))
        m_scene.volumeLibName.clear();
    m_scene.volumeCode = code;
    m_scene.volumeEnabled = true;
    // Run = avvio esplicito: riarma lo stop manuale.
    m_userStoppedVolumeClock = false;
    syncVolumeToEngine();
    // Come lo sfondo: un Run esplicito fa girare l'orologio se il codice usa
    // il tempo, anche a master fermo (lo riallinea il prossimo ricalcolo).
    gl->setVolumeAnimating(hasTimeVariable(code));
    refreshTextureCheckbox();
    updateTextureUIState(true, true);
    onColorTargetChanged();
    refreshConstants();
    updateMasterButtonState();
    updateScriptButtonText();
    syncTextureTreeSelection();
}

void MainWindow::applyLibraryTextureToVolume(const LibraryItem &data)
{
    // L'ancora e il messaggio della voce, i suoi colori, poi il suo codice
    // nello slot e nel motore (come lo sfondo, applyLibraryTextureToBackground).
    m_scene.volumeHintText = data.hintText.trimmed();
    m_scene.volumeHintSeconds = data.hintSeconds;
    showLoadedTextureHint(QString(), m_scene.volumeHintText, QString(), data.hintSeconds);
    if (data.hasCustomColors) {
        m_scene.volumeCol1 = QColor(data.color1);
        m_scene.volumeCol2 = QColor(data.color2);
    }
    setScriptText(SlotVolumeTexture, data.scriptCode);
    GLWidget *gl = ui->glWidget;
    QString error;
    if (gl && !gl->validateVolumeCode(data.scriptCode, &error)) {
        showShaderError(QStringLiteral("Syntax Error (Volume Texture)"), error);
        return;
    }
    m_scene.volumeCode = data.scriptCode;
    m_scene.volumeLibName = data.name.trimmed();
    m_scene.volumeEnabled = true;
    m_userStoppedVolumeClock = false;
    if (gl) gl->resetVolumeTime();
    syncVolumeToEngine();
    if (gl) gl->setVolumeAnimating(hasTimeVariable(m_scene.volumeCode));
    refreshTextureCheckbox();
    updateTextureUIState(true, true);
    onColorTargetChanged();
    refreshConstants();
    updateMasterButtonState();
    updateScriptButtonText();
}

QJsonObject MainWindow::volumeJson() const
{
    QJsonObject v;
    if (!volumeHasContent()) return v;
    v["enabled"] = m_scene.volumeEnabled;
    // Lo script del dock (anche non eseguito, come per lo sfondo), o il codice applicato.
    const QString code = m_scene.volumeScriptText.trimmed().isEmpty() ? m_scene.volumeCode
                                                                      : m_scene.volumeScriptText;
    v["code"] = code;
    if (!m_scene.volumeLibName.isEmpty()) v["libName"] = m_scene.volumeLibName;
    v["col1"] = m_scene.volumeCol1.name();
    v["col2"] = m_scene.volumeCol2.name();
    v["scale"] = double(m_scene.volumeScale);
    v["reach"] = double(m_scene.volumeReach);
    v["density"] = double(m_scene.volumeDensity);
    if (m_scene.volumeQuality > 0) v["quality"] = m_scene.volumeQuality;
    if (!m_scene.volumeHintText.isEmpty()) {
        v["hintText"] = m_scene.volumeHintText;
        v["hintSeconds"] = double(m_scene.volumeHintSeconds);
    }
    return v;
}

void MainWindow::volumeFromJson(const QJsonObject &v, SceneState *s)
{
    const SceneState def;
    s->volumeEnabled = v.value(QStringLiteral("enabled")).toBool(false);
    s->volumeCode = v.value(QStringLiteral("code")).toString();
    s->volumeScriptText = s->volumeCode;
    s->volumeLibName = v.value(QStringLiteral("libName")).toString().trimmed();
    const QColor c1(v.value(QStringLiteral("col1")).toString());
    const QColor c2(v.value(QStringLiteral("col2")).toString());
    s->volumeCol1 = c1.isValid() ? c1 : def.volumeCol1;
    s->volumeCol2 = c2.isValid() ? c2 : def.volumeCol2;
    s->volumeScale = float(v.value(QStringLiteral("scale")).toDouble(def.volumeScale));
    s->volumeReach = float(v.value(QStringLiteral("reach")).toDouble(def.volumeReach));
    s->volumeDensity = float(v.value(QStringLiteral("density")).toDouble(def.volumeDensity));
    s->volumeQuality = v.value(QStringLiteral("quality")).toInt(-1);
    s->volumeHintText = v.value(QStringLiteral("hintText")).toString().trimmed();
    s->volumeHintSeconds = float(v.value(QStringLiteral("hintSeconds")).toDouble(def.volumeHintSeconds));
}
