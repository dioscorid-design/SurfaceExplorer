// mainwindow_volume.cpp - MainWindow: IL VOLUME. Il bersaglio
// Volume del Renderer (nelle scene R3, H3 e S3), accanto a Background: col Volume
// scelto il checkbox Texture lo accende, i colori sono i suoi, la Library da'
// le texture di Textures > Volumes, il dock Script ne mostra il codice, e al
// posto della forma dello sfondo ci sono i suoi cursori Scale, Reach, Density
// e Quality. Scelte dell'utente, 2026-12-05; H3 e S3 dal 2026-12-06 (il gas si
// disegna da dentro e da fuori). DENTRO UN OGGETTO (2026-12-11): col
// bersaglio Volume e un oggetto selezionato il volume e' il suo, il gas solo
// dentro di lui e fissato a lui, con Scale e Density sue; Reach e Quality
// restano della scena (si vedono con l'ambiente selezionato). Per ora gli
// oggetti chiusi delle scene R3, e di ray marching in H3 e S3. Il disegno e' in glwidget_volume.cpp.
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
// DENSITY ARRIVA A ZERO, all'estremo sinistro: il volume di un oggetto a zero lo
// tiene vuoto (il gas della scena non ci entra, glwidget_volume.cpp).
float densityFromSlider(int v) { return v <= 0 ? 0.0f : tenfoldFromSlider(v); }
int sliderFromDensity(float x) { return x <= 0.0f ? 0 : std::max(1, sliderFromTenfold(x)); }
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
    if (m_sceneSpace != SceneSpace::Space3D && !sceneSpaceCurved()) return false;
    const GLWidget *gl = ui->glWidget;
    const int k = gl ? gl->selectedObject() : 0;
    return k == 0 || gl->objectVolumeHasInside(k);
}

// IL VOLUME DEL SELEZIONATO NEL MOTORE: l'ambiente il volume della scena, un
// oggetto il suo.
bool MainWindow::editedVolumeAnimating() const
{
    const GLWidget *gl = ui->glWidget;
    if (!gl) return false;
    const int k = gl->selectedObject();
    return k == 0 ? gl->isVolumeAnimating() : gl->objectVolumeAnimating(k);
}

void MainWindow::setEditedVolumeAnimating(bool animating)
{
    GLWidget *gl = ui->glWidget;
    if (!gl) return;
    const int k = gl->selectedObject();
    if (k == 0) gl->setVolumeAnimating(animating);
    else gl->setObjectVolumeAnimating(k, animating);
}

void MainWindow::resetEditedVolumeTime()
{
    GLWidget *gl = ui->glWidget;
    if (!gl) return;
    const int k = gl->selectedObject();
    if (k == 0) gl->resetVolumeTime();
    else gl->resetObjectVolumeTime(k);
}

bool MainWindow::editedVolumeShown() const
{
    const GLWidget *gl = ui->glWidget;
    if (!gl) return false;
    const int k = gl->selectedObject();
    return k == 0 ? gl->volumeShown() : gl->objectVolumeShown(k);
}

QString MainWindow::editedVolumeError() const
{
    const GLWidget *gl = ui->glWidget;
    if (!gl) return QString();
    const int k = gl->selectedObject();
    return k == 0 ? gl->volumeError() : gl->objectVolumeError(k);
}

bool MainWindow::validateEditedVolumeCode(const QString &code, QString *error) const
{
    GLWidget *gl = ui->glWidget;
    if (!gl) return true;
    const int k = gl->selectedObject();
    return k == 0 ? gl->validateVolumeCode(code, error) : gl->validateObjectVolumeCode(k, code, error);
}

void MainWindow::pushVolumeColors()
{
    GLWidget *gl = ui->glWidget;
    if (!gl) return;
    const int k = gl->selectedObject();
    if (k == 0) gl->setVolumeColors(m_scene.volume.col1, m_scene.volume.col2);
    else gl->setObjectVolumeColors(k, m_scene.volume.col1, m_scene.volume.col2);
}

void MainWindow::setupVolumeControls()
{
    // IL RADIO, accanto a Background e nel suo gruppo esclusivo.
    m_radioVolume = new QRadioButton(QStringLiteral("Volume"), ui->panelBackgroundTarget);
    m_radioVolume->setObjectName(QStringLiteral("radioVolume"));
    m_radioVolume->setToolTip(QStringLiteral(
        "The volume: glowing gas and dust. With the Environment selected it fills the space of an R³, H³ or S³ "
        "scene, and the objects sit inside it: the gas between the camera and an object veils it. In H³ and S³ it "
        "shows from inside and, in the views from outside, inside the model. With an object selected the gas fills "
        "only the inside of that object and moves with it (closed surfaces of an R³ scene, closed ray marching ones in H³ and S³); an opaque "
        "object hides it, so make it transparent or fly inside. Its texture comes from Library > Textures > Volumes: "
        "picking one there selects Volume by itself, and another kind of texture goes back to the target you had. "
        "The colours, the Texture checkbox and the Script dock act on it."));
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
                       "away and the background shows. In S³ at most one turn around the space. The gas inside "
                       "objects does not depend on it."),
        m_volumeReachSlider, m_volumeReachLabel);
    row(QStringLiteral("Density"),
        QStringLiteral("Thinner or thicker gas, up to ten times: how much it glows, and how much it veils the "
                       "objects and the background. At the far left there is none: an object with its own "
                       "volume is then empty inside, even in the gas of the scene."),
        m_volumeDensitySlider, m_volumeDensityLabel);
    row(QStringLiteral("Quality"),
        QStringLiteral("How fine the gas is computed: higher is sharper and costs more. On phones it starts "
                       "lower. It belongs to the scene, for every volume."),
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
    // Scale e Density sono del volume del selezionato; Reach e Quality della scena.
    connect(m_volumeScaleSlider, &QSlider::valueChanged, this, [this](int v) {
        m_scene.volume.scale = tenfoldFromSlider(v);
        if (GLWidget *gl = ui->glWidget) {
            const int k = gl->selectedObject();
            if (k == 0) gl->setVolumeScale(m_scene.volume.scale);
            else gl->setObjectVolumeScale(k, m_scene.volume.scale);
        }
        m_volumeScaleLabel->setText(twoDecimals(m_scene.volume.scale));
    });
    // LO ZOOM COI GESTI (tasto 3D Texture del dock Script): la Scale esatta, non a
    // passi del cursore, che la mostra; gli stessi limiti.
    connect(ui->glWidget, &GLWidget::volumeZoomRequested, this, [this](float factor) {
        if (!editingVolume()) return;
        m_scene.volume.scale = std::clamp(m_scene.volume.scale * factor, tenfoldFromSlider(0),
                                          tenfoldFromSlider(kLogSliderMax));
        GLWidget *gl = ui->glWidget;
        const int k = gl->selectedObject();
        if (k == 0) gl->setVolumeScale(m_scene.volume.scale);
        else gl->setObjectVolumeScale(k, m_scene.volume.scale);
        refreshVolumeControls();
    });
    connect(m_volumeReachSlider, &QSlider::valueChanged, this, [this](int v) {
        m_scene.volumeReach = reachFromSlider(v);
        if (ui->glWidget) ui->glWidget->setVolumeReach(m_scene.volumeReach);
        m_volumeReachLabel->setText(QString::number(double(m_scene.volumeReach), 'f', 1));
    });
    connect(m_volumeDensitySlider, &QSlider::valueChanged, this, [this](int v) {
        m_scene.volume.density = densityFromSlider(v);
        if (GLWidget *gl = ui->glWidget) {
            const int k = gl->selectedObject();
            if (k == 0) gl->setVolumeDensity(m_scene.volume.density);
            else gl->setObjectVolumeDensity(k, m_scene.volume.density);
        }
        m_volumeDensityLabel->setText(twoDecimals(m_scene.volume.density));
    });
    connect(m_volumeQualitySlider, &QSlider::valueChanged, this, [this](int v) {
        m_scene.volumeQuality = v;
        if (ui->glWidget) ui->glWidget->setVolumeTilePixels(GLWidget::volumeTileForQuality(v));
        m_volumeQualityLabel->setText(QString::number(v));
    });
    refreshVolumeControls();
    // Una superficie di ray marching che si apre o si chiude (costanti, cubo di
    // taglio, pieno o guscio, tempo): il radio segue.
    connect(ui->glWidget, &GLWidget::objectVolumeInsideChanged, this, &MainWindow::refreshVolumeTargetAvailability);
}

void MainWindow::refreshVolumeControls()
{
    if (!m_volumeScaleSlider) return;
    const int quality = m_scene.volumeQuality > 0 ? m_scene.volumeQuality : GLWidget::defaultVolumeQuality();
    {
        const QSignalBlocker b1(m_volumeScaleSlider), b2(m_volumeReachSlider), b3(m_volumeDensitySlider),
                             b4(m_volumeQualitySlider);
        m_volumeScaleSlider->setValue(sliderFromTenfold(m_scene.volume.scale));
        m_volumeReachSlider->setValue(sliderFromReach(m_scene.volumeReach));
        m_volumeDensitySlider->setValue(sliderFromDensity(m_scene.volume.density));
        m_volumeQualitySlider->setValue(quality);
    }
    m_volumeScaleLabel->setText(twoDecimals(m_scene.volume.scale));
    m_volumeReachLabel->setText(QString::number(double(m_scene.volumeReach), 'f', 1));
    m_volumeDensityLabel->setText(twoDecimals(m_scene.volume.density));
    m_volumeQualityLabel->setText(QString::number(quality));
    // Il pannello al posto della forma dello sfondo, col bersaglio Volume.
    // Reach e Quality sono della scena: con l'ambiente selezionato.
    const bool environment = !ui->glWidget || ui->glWidget->selectedObject() == 0;
    m_volumeReachSlider->parentWidget()->setVisible(environment);
    m_volumeQualitySlider->parentWidget()->setVisible(environment);
    m_volumePanel->setVisible(editingVolume());
    if (ui->panelBgLock) ui->panelBgLock->setVisible(!editingVolume());
}

void MainWindow::refreshVolumeTargetAvailability()
{
    if (!m_radioVolume) return;
    const bool available = volumeTargetAvailable();
    m_radioVolume->setVisible(available);
    // Fuori dalle scene R3, H3 e S3 (nel 4D), o su un oggetto senza dentro,
    // col bersaglio Volume: il dock torna sullo sfondo (il volume resta, e si
    // rivede tornando).
    // Il bersaglio di prima del Volume, o la superficie, o lo sfondo: il primo
    // acceso (per un oggetto lo sfondo e' spento, e' della scena).
    if (!available && editingVolume()) {
        QAbstractButton *radio = radioForTarget(m_targetBeforeVolume == EditTarget::Volume ? EditTarget::Surface
                                                                                           : m_targetBeforeVolume);
        if (!radio || !radio->isEnabled()) radio = ui->radioSurface;
        if (!radio || !radio->isEnabled()) radio = ui->radioBackground;
        if (radio) radio->click();
    }
    refreshVolumeControls();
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
    if (!radio || !radio->isEnabled()) radio = ui->radioSurface;   // su un oggetto lo sfondo e' spento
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

// IL GIRO DEGLI OGGETTI (master START e STOP, scena salvata) li seleziona uno
// alla volta: su uno senza volume il dock lascia il bersaglio Volume, e tornato
// al selezionato di prima restava su Background o Shape, con lo zoom del volume
// spento (trovato il 2026-12-13).
MainWindow::VolumeTarget MainWindow::volumeTarget() const
{
    return { editingVolume(), ui->glWidget && ui->glWidget->volumeZoomMode(), m_targetBeforeVolume };
}

void MainWindow::restoreVolumeTarget(const VolumeTarget &target)
{
    if (!target.editing || !volumeTargetAvailable()) return;
    if (!editingVolume()) m_radioVolume->click();
    m_targetBeforeVolume = target.before;
    if (target.zoom && ui->btnFlatPreview->isEnabled()) ui->btnFlatPreview->setChecked(true);
}

bool MainWindow::volumeWantsClock() const
{
    return !m_masterStopped && !m_userStoppedVolumeClock && m_scene.volume.enabled
           && hasTimeVariable(m_scene.volume.code);
}

bool MainWindow::volumeHasContent() const
{
    return m_scene.volume.enabled || !m_scene.volume.code.trimmed().isEmpty()
           || !m_scene.volume.scriptText.trimmed().isEmpty();
}

void MainWindow::syncVolumeToEngine()
{
    GLWidget *gl = ui->glWidget;
    if (!gl) return;
    const ObjectState::VolumeData &v = m_scene.volume;
    const int k = gl->selectedObject();
    if (k == 0) {
        gl->setVolumeCode(v.code);
        gl->setVolumeScale(v.scale);
        gl->setVolumeDensity(v.density);
        gl->setVolumeEnabled(v.enabled);
    } else {
        gl->setObjectVolumeCode(k, v.code);
        gl->setObjectVolumeScale(k, v.scale);
        gl->setObjectVolumeDensity(k, v.density);
        gl->setObjectVolumeEnabled(k, v.enabled);
    }
    pushVolumeColors();
    setEditedVolumeAnimating(volumeWantsClock());
    // Della scena.
    gl->setVolumeReach(m_scene.volumeReach);
    gl->setVolumeTilePixels(GLWidget::volumeTileForQuality(
        m_scene.volumeQuality > 0 ? m_scene.volumeQuality : GLWidget::defaultVolumeQuality()));
    refreshVolumeControls();
}

void MainWindow::onVolumeCheckboxToggled(bool checked)
{
    m_scene.volume.enabled = checked;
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
    if (!validateEditedVolumeCode(code, &error)) {
        showShaderError(QStringLiteral("Syntax Error (Volume Texture)"), error);
        return;
    }
    // Scritto a mano: non e' piu' la voce della Library da cui veniva.
    if (TextureCode::cleanForComparison(code) != TextureCode::cleanForComparison(m_scene.volume.code))
        m_scene.volume.libName.clear();
    m_scene.volume.code = code;
    m_scene.volume.enabled = true;
    // Run = avvio esplicito: riarma lo stop manuale.
    m_userStoppedVolumeClock = false;
    syncVolumeToEngine();
    // Come lo sfondo: un Run esplicito fa girare l'orologio se il codice usa
    // il tempo, anche a master fermo (lo riallinea il prossimo ricalcolo).
    setEditedVolumeAnimating(hasTimeVariable(code));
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
    m_scene.volume.hintText = data.hintText.trimmed();
    m_scene.volume.hintSeconds = data.hintSeconds;
    showLoadedTextureHint(QString(), m_scene.volume.hintText, QString(), data.hintSeconds);
    if (data.hasCustomColors) {
        m_scene.volume.col1 = QColor(data.color1);
        m_scene.volume.col2 = QColor(data.color2);
    }
    setScriptText(SlotVolumeTexture, data.scriptCode);
    GLWidget *gl = ui->glWidget;
    QString error;
    if (gl && !validateEditedVolumeCode(data.scriptCode, &error)) {
        showShaderError(QStringLiteral("Syntax Error (Volume Texture)"), error);
        return;
    }
    m_scene.volume.code = data.scriptCode;
    m_scene.volume.libName = data.name.trimmed();
    m_scene.volume.enabled = true;
    m_userStoppedVolumeClock = false;
    resetEditedVolumeTime();
    syncVolumeToEngine();
    if (gl) setEditedVolumeAnimating(hasTimeVariable(m_scene.volume.code));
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
    v["enabled"] = m_scene.volume.enabled;
    // Lo script del dock (anche non eseguito, come per lo sfondo), o il codice applicato.
    const QString code = m_scene.volume.scriptText.trimmed().isEmpty() ? m_scene.volume.code
                                                                      : m_scene.volume.scriptText;
    v["code"] = code;
    if (!m_scene.volume.libName.isEmpty()) v["libName"] = m_scene.volume.libName;
    v["col1"] = m_scene.volume.col1.name();
    v["col2"] = m_scene.volume.col2.name();
    v["scale"] = double(m_scene.volume.scale);
    v["density"] = double(m_scene.volume.density);
    // Reach e Quality sono della scena: nel record dell'ambiente.
    if (!ui->glWidget || ui->glWidget->selectedObject() == 0) {
        v["reach"] = double(m_scene.volumeReach);
        if (m_scene.volumeQuality > 0) v["quality"] = m_scene.volumeQuality;
    }
    if (!m_scene.volume.hintText.isEmpty()) {
        v["hintText"] = m_scene.volume.hintText;
        v["hintSeconds"] = double(m_scene.volume.hintSeconds);
    }
    return v;
}

void MainWindow::volumeFromJson(const QJsonObject &v, SceneState *s)
{
    const SceneState def;
    s->volume.enabled = v.value(QStringLiteral("enabled")).toBool(false);
    s->volume.code = v.value(QStringLiteral("code")).toString();
    s->volume.scriptText = s->volume.code;
    s->volume.libName = v.value(QStringLiteral("libName")).toString().trimmed();
    const QColor c1(v.value(QStringLiteral("col1")).toString());
    const QColor c2(v.value(QStringLiteral("col2")).toString());
    s->volume.col1 = c1.isValid() ? c1 : def.volume.col1;
    s->volume.col2 = c2.isValid() ? c2 : def.volume.col2;
    s->volume.scale = float(v.value(QStringLiteral("scale")).toDouble(def.volume.scale));
    s->volumeReach = float(v.value(QStringLiteral("reach")).toDouble(def.volumeReach));
    s->volume.density = float(v.value(QStringLiteral("density")).toDouble(def.volume.density));
    s->volumeQuality = v.value(QStringLiteral("quality")).toInt(-1);
    s->volume.hintText = v.value(QStringLiteral("hintText")).toString().trimmed();
    s->volume.hintSeconds = float(v.value(QStringLiteral("hintSeconds")).toDouble(def.volume.hintSeconds));
}
