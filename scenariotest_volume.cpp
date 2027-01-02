// scenariotest_volume.cpp - Gli scenari del volume della scena (gas e polvere
// che riempiono lo spazio di una scena R3, H3 o S3, glwidget_volume.cpp e
// mainwindow_volume.cpp): sezione "scene-volume" di ScenarioTest, in un file suo.
#include "scenariotest.h"

#include "mainwindow.h"
#include "mainwindow_p.h"
#include "ui_mainwindow.h"
#include "glwidget.h"
#include "presetserializer.h"

#include <QElapsedTimer>
#include <QTouchEvent>
#include <QWheelEvent>
#include <QWindow>
#include <QtGui/private/qeventpoint_p.h>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QDir>
#include <QDirIterator>
#include <cmath>

void ScenarioTest::runSceneVolumeScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    Ui::MainWindow *ui = m_mw->ui;
    using Space = MainWindow::SceneSpace;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Volume della scena: gas che riempie una scena R3, H3 o S3, oggetti immersi; il bersaglio "
                                  "Volume del Renderer, i suoi cursori, lo Script, Save e load =="));
    const QString kTorus = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json");
    const QString kSphere = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Sphere.json");
    QRadioButton *radio = m_mw->m_radioVolume;
    if (!radio || !m_mw->m_volumePanel) {
        check(false, QStringLiteral("il radio Volume o il suo pannello mancano"));
        return;
    }

    const auto newScene = [this]() {
        m_discardOnPrompt = true;
        m_mw->onNewSceneClicked();
        wait(300);
        m_discardOnPrompt = false;
    };
    const auto shot = [&](const QString &file) {
        wait(200);
        const QImage img = gl->grabFramebuffer();
        img.save(m_outDir + QLatin1Char('/') + file);
        return img;
    };
    // Il tempo di un fotogramma, in millisecondi (grab sincroni: render e lettura).
    const auto frameMs = [&](int frames) {
        gl->grabFramebuffer();
        QElapsedTimer timer;
        timer.start();
        for (int k = 0; k < frames; ++k) gl->grabFramebuffer();
        return double(timer.nsecsElapsed()) / 1e6 / frames;
    };
    const auto differing = [](const QImage &a, const QImage &b) {
        if (a.size() != b.size()) return -1;
        int n = 0;
        for (int y = 0; y < a.height(); y += 4)
            for (int x = 0; x < a.width(); x += 4)
                if (a.pixel(x, y) != b.pixel(x, y)) ++n;
        return n;
    };

    // I file di Nebula e di una texture procedurale della Library, per il
    // clic vero sulla voce (selectTexture).
    QString nebulaFile, procFile, procCode, procName;
    for (const LibraryItem &it : m_mw->m_libraryManager.m_textures) {
        if (it.isVolume && it.name == QLatin1String("Nebula")) nebulaFile = it.filePath;
        if (procFile.isEmpty() && !it.isVolume && !it.isImage && !it.isImplicitMode) {
            procFile = it.filePath;
            procName = it.name;
            procCode = it.textureCode.isEmpty() ? it.scriptCode : it.textureCode;
        }
    }

    // FUORI DA UNA SCENA 3D il radio non c'e'.
    newScene();
    check(!radio->isVisible() || !radio->isVisibleTo(ui->panelBackgroundTarget),
          QStringLiteral("dopo NEW, senza scena: il radio Volume non c'e'"));
    // Una texture Volumes fuori dalle scene: rifiutata, e l'avviso dice di
    // avviare una scena (il bersaglio Volume lo sceglie poi da se').
    if (!nebulaFile.isEmpty()) {
        m_lastPopup.clear();
        selectTexture(nebulaFile);
        check(m_lastPopup.contains(QLatin1String("Volume textures fill the space"))
                  && m_lastPopup.contains(QLatin1String("Start an R")) && !m_mw->editingVolume()
                  && !m_mw->m_scene.volume.enabled,
              QStringLiteral("Nebula dalla Library senza scena: rifiutata, l'avviso dice di avviare una scena (%1)")
                  .arg(m_lastPopup.simplified()));
        newScene();
    }
    m_mw->startScene(Space::Space4D);
    wait(200);
    check(!radio->isVisibleTo(ui->panelBackgroundTarget), QStringLiteral("scena 4D: il radio Volume non c'e'"));
    newScene();
    m_mw->startScene(Space::Space3D);
    wait(300);
    check(radio->isVisibleTo(ui->panelBackgroundTarget), QStringLiteral("scena 3D: il radio Volume c'e'"));
    if (!buildSceneOn(false, kTorus)) return;
    wait(300);
    // Il volume della scena e' quello dell'ambiente (2026-12-11: il bersaglio
    // Volume agisce sul selezionato); il toro, chiuso, ha il suo.
    m_mw->selectSceneObjectFromUi(1);
    wait(1200);   // la sonda del bordo aspetta che la geometria si fermi
    const bool torusVolume = radio->isVisibleTo(ui->panelBackgroundTarget) && gl->objectVolumeHasInside(1);
    m_mw->selectSceneObjectFromUi(0);
    wait(150);
    check(torusVolume && radio->isVisibleTo(ui->panelBackgroundTarget),
          QStringLiteral("il radio Volume c'e' col toro selezionato (chiuso) e con l'ambiente"));

    // IL CLIC SU VOLUME: il bersaglio, i cursori al posto della forma, la casella.
    const QImage off = shot(QStringLiteral("scene-volume-off.png"));
    const double msOff = frameMs(20);
    radio->click();
    wait(200);
    check(m_mw->editingVolume() && radio->isChecked() && !ui->radioBackground->isChecked()
              && !ui->radioSurface->isChecked(),
          QStringLiteral("clic su Volume: il bersaglio e' il volume, gli altri radio spenti"));
    check(m_mw->m_volumePanel->isVisibleTo(ui->panelBackgroundControls)
              && !ui->panelBgLock->isVisibleTo(ui->panelBackgroundControls),
          QStringLiteral("col Volume i suoi cursori al posto della forma dello sfondo"));
    check(ui->chkBoxTexture->text() == QLatin1String("Volume Texture") && ui->chkBoxTexture->isEnabled()
              && !ui->chkBoxTexture->isChecked(),
          QStringLiteral("la casella dice Volume Texture, accesa, senza spunta (%1)").arg(ui->chkBoxTexture->text()));
    check(!ui->panelSurfaceModes->isEnabled() && !ui->btnFlatPreview->isEnabled(),
          QStringLiteral("col Volume i modi della superficie e la vista 2D sono spenti"));

    // LA CASELLA: il volume di prova del motore, che si vede.
    ui->chkBoxTexture->click();
    const QImage on = shot(QStringLiteral("scene-volume-on.png"));
    check(m_mw->m_scene.volume.enabled && gl->isVolumeEnabled() && gl->volumeShown() && gl->volumeError().isEmpty(),
          QStringLiteral("casella spuntata: il volume di prova si disegna, il codice compila (%1)").arg(gl->volumeError()));
    const int changed = differing(off, on);
    check(changed > 100, QStringLiteral("col volume l'immagine cambia (%1 punti su %2)")
                             .arg(changed).arg((off.width() / 4) * (off.height() / 4)));
    check(ui->radioTexColor1->isEnabled() && ui->radioTexColor2->isEnabled() && ui->sliderR->isEnabled(),
          QStringLiteral("il volume di prova usa i due colori: Color 1/2 e gli slider accesi"));
    const double msOn = frameMs(20);
    m_lines.append(QStringLiteral("   tempo per fotogramma (grab): senza volume %1 ms, col volume %2 ms, %3x%4 pixel, colonne di %5 px")
                       .arg(msOff, 0, 'f', 1).arg(msOn, 0, 'f', 1).arg(on.width()).arg(on.height())
                       .arg(gl->volumeTilePixels()));

    // IL COLORE: lo slider R su Color 1 cambia il colore del volume.
    ui->radioTexColor1->click();
    const QColor before = m_mw->m_scene.volume.col1;
    ui->sliderR->setValue(before.red() > 128 ? 20 : 240);
    wait(100);
    check(m_mw->m_scene.volume.col1.red() == ui->sliderR->value() && m_mw->m_scene.volume.col1 != before,
          QStringLiteral("slider R con Color 1: cambia il colore 1 del volume (%1 -> %2)")
              .arg(before.name(), m_mw->m_scene.volume.col1.name()));

    // I CURSORI: Density, Quality, Scale, Reach scrivono scena e motore.
    m_mw->m_volumeDensitySlider->setValue(m_mw->m_volumeDensitySlider->maximum());
    m_mw->m_volumeQualitySlider->setValue(GLWidget::kVolumeQualityMax);
    m_mw->m_volumeScaleSlider->setValue(50);
    m_mw->m_volumeReachSlider->setValue(m_mw->m_volumeReachSlider->maximum());
    wait(100);
    check(std::abs(gl->volumeDensity() - 10.0f) < 0.01f && std::abs(m_mw->m_scene.volume.density - 10.0f) < 0.01f,
          QStringLiteral("Density al massimo: 10 (%1)").arg(gl->volumeDensity()));
    check(gl->volumeTilePixels() == 2 && m_mw->m_scene.volumeQuality == GLWidget::kVolumeQualityMax,
          QStringLiteral("Quality al massimo: colonne di 2 pixel (%1)").arg(gl->volumeTilePixels()));
    check(std::abs(gl->volumeScale() - std::sqrt(0.1f)) < 0.01f,
          QStringLiteral("Scale a un quarto: 0.32 (%1)").arg(gl->volumeScale()));
    check(std::abs(gl->volumeReach() - 200.0f) < 0.01f, QStringLiteral("Reach al massimo: 200 (%1)").arg(gl->volumeReach()));
    shot(QStringLiteral("scene-volume-dense.png"));
    m_lines.append(QStringLiteral("   colonne di 2 px, Density 10: %1 ms").arg(frameMs(10), 0, 'f', 1));
    // OLTRE IL LIMITE DELLE TEXTURE 3D (2026-12-08): a colonne di 2 pixel, una
    // vista di 5120 (Studio Display a tutto schermo) chiedeva una griglia di
    // 2560 e Metal fermava l'app. La griglia resta entro 2048 per lato, e una
    // cattura a 6000 pixel col volume acceso si fa (prima: crash qui).
    {
        const QSize g5k = GLWidget::volumeGridFor(QSize(5120, 2880), 2);
        const QSize g2 = GLWidget::volumeGridFor(QSize(1702, 880), 2);
        check(g5k.width() <= GLWidget::kVolumeGridMax && g5k.height() <= GLWidget::kVolumeGridMax
                  && g2 == QSize(851, 440),
              QStringLiteral("griglia del gas entro %1 per lato: 5120x2880 a colonne di 2 -> %2x%3 (prima 2560x1440); "
                             "1702x880 resta %4x%5")
                  .arg(GLWidget::kVolumeGridMax).arg(g5k.width()).arg(g5k.height()).arg(g2.width()).arg(g2.height()));
        // La cattura ad alta risoluzione disegna davvero a 6000 pixel (come
        // l'Image capture): anche cosi' la griglia andava oltre il limite.
        gl->beginHiResCapture(6000, 3376);
        const QImage wide = gl->getFrameForVideo(6000, 3376, true);
        const QSize used = gl->m_vol.gridSize;
        gl->endHiResCapture();
        wait(200);
        check(!wide.isNull() && wide.width() == 6000 && wide.height() == 3376 && gl->volumeError().isEmpty()
                  && used.width() <= GLWidget::kVolumeGridMax && used.height() <= GLWidget::kVolumeGridMax
                  && used.width() > 0,
              QStringLiteral("cattura a 6000x3376 col volume a colonne di 2 px: fatta (%1x%2), griglia %3x%4 %5")
                  .arg(wide.width()).arg(wide.height()).arg(used.width()).arg(used.height()).arg(gl->volumeError()));
    }
    m_mw->m_volumeDensitySlider->setValue(100);
    m_mw->m_volumeQualitySlider->setValue(GLWidget::defaultVolumeQuality());
    m_mw->m_volumeScaleSlider->setValue(100);
    m_mw->m_volumeReachSlider->setValue(140);   // 2 * 100^0.7 = 50.2
    wait(100);

    // LO SCRIPT: un codice animato, eseguito col Run del dock.
    setScriptMode(MainWindow::ScriptModeTexture);
    const QString animated = QStringLiteral(
        "vec4 volume(vec3 p) {\n"
        "    float d = vol_fbm(p * 0.4 + vec3(0.0, 0.0, 0.3 * t), 4);\n"
        "    d = smoothstep(0.5, 0.8, d);\n"
        "    return vec4(u_col1 * d * 0.6 + u_col2 * 0.05, d * 0.3);\n"
        "}\n");
    m_mw->setScriptText(MainWindow::SlotVolumeTexture, animated);
    m_mw->updateScriptButtonText();
    check(ui->txtScriptEditor->toPlainText() == animated
              && ui->btnRunCurrentScript->text() == QLatin1String("Run Volume Texture"),
          QStringLiteral("dock Script col Volume: l'editor mostra il suo slot, il tasto dice Run Volume Texture (%1)")
              .arg(ui->btnRunCurrentScript->text()));
    ui->btnRunCurrentScript->click();
    wait(300);
    const float t0 = gl->volumeTime();
    wait(500);
    check(m_mw->m_scene.volume.code == animated && gl->volumeCode() == animated && gl->isVolumeAnimating()
              && gl->volumeTime() > t0 && m_mw->m_scene.volume.libName.isEmpty(),
          QStringLiteral("Run: il codice va nel volume, l'orologio gira (%1 -> %2 s)").arg(t0).arg(gl->volumeTime()));
    check(ui->btnRunCurrentScript->text() == QLatin1String("Stop Volume Texture"),
          QStringLiteral("orologio in moto: il tasto dice Stop Volume Texture (%1)").arg(ui->btnRunCurrentScript->text()));
    ui->btnRunCurrentScript->click();
    wait(200);
    const float t1 = gl->volumeTime();
    wait(400);
    check(!gl->isVolumeAnimating() && std::abs(gl->volumeTime() - t1) < 1e-6f && m_mw->m_userStoppedVolumeClock,
          QStringLiteral("Stop: l'orologio del volume si ferma (%1 s)").arg(gl->volumeTime()));
    ui->btnRunCurrentScript->click();
    wait(300);
    check(gl->isVolumeAnimating() && !m_mw->m_userStoppedVolumeClock,
          QStringLiteral("Run di nuovo: l'orologio riparte"));
    // Il master: STOP ferma anche il volume, START lo riaccende.
    if (m_mw->m_btnStart->text().toUpper() == QLatin1String("STOP")) m_mw->m_btnStart->click();
    else m_mw->performMasterStop();
    wait(100);
    check(!gl->isVolumeAnimating(), QStringLiteral("master STOP: il volume si ferma"));
    check(m_mw->m_btnStart->text().toUpper() == QLatin1String("START"),
          QStringLiteral("dopo lo STOP il master dice START (%1)").arg(m_mw->m_btnStart->text()));
    m_mw->m_btnStart->click();
    wait(200);
    check(gl->isVolumeAnimating(), QStringLiteral("master START: il volume riparte"));
    check(m_mw->editingVolume() && radio->isChecked() && ui->btnFlatPreview->isEnabled(),
          QStringLiteral("dopo STOP e START del master il bersaglio resta il Volume"));
    ui->btnFlatPreview->click();
    m_mw->performMasterStop();
    m_mw->m_btnStart->click();
    wait(200);
    check(gl->volumeZoomMode() && ui->btnFlatPreview->isChecked() && gl->isVolumeAnimating(),
          QStringLiteral("e lo zoom del volume resta acceso"));
    ui->btnFlatPreview->click();
    shot(QStringLiteral("scene-volume-script.png"));

    volumeZoomChecks();

    // UNA TEXTURE NON VOLUME col bersaglio Volume (richiesta dell'utente,
    // 2026-12-06): il bersaglio torna quello di prima del Volume, e la
    // texture va li'; il volume resta. Poi di nuovo il Volume.
    if (!procFile.isEmpty()) {
        QAbstractButton *expected = m_mw->radioForTarget(m_mw->m_targetBeforeVolume);
        if (!expected || !expected->isEnabled()) expected = ui->radioBackground;
        m_lastPopup.clear();
        const QString codeBefore = m_mw->m_scene.volume.code;
        selectTexture(procFile);
        check(!m_mw->editingVolume() && expected->isChecked() && !radio->isChecked() && m_lastPopup.isEmpty()
                  && m_mw->m_scene.volume.code == codeBefore,
              QStringLiteral("texture procedurale dalla Library col Volume: il bersaglio torna %1, il volume resta (%2)")
                  .arg(expected->text(), m_lastPopup));
        radio->click();
        wait(200);
    }

    // SAVE della scena e LOAD: il volume nel record dell'ambiente, e torna.
    PresetSerializer::MotionRunState run;
    const QJsonObject scene = m_mw->m_presetSerializer->buildSceneJson(QStringLiteral("Volume"), run, false);
    const QJsonObject vol = scene.value(QStringLiteral("environment")).toObject().value(QStringLiteral("volume")).toObject();
    check(vol.value(QStringLiteral("enabled")).toBool() && vol.value(QStringLiteral("code")).toString() == animated
              && std::abs(vol.value(QStringLiteral("reach")).toDouble() - m_mw->m_scene.volumeReach) < 1e-3
              && vol.value(QStringLiteral("col1")).toString() == m_mw->m_scene.volume.col1.name(),
          QStringLiteral("Save della scena: il volume nel record dell'ambiente (acceso, codice, Reach, colore)"));
    const QString path = m_outDir + QStringLiteral("/scene-volume.json");
    {
        QFile f(path);
        check(f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(scene).toJson()) > 0,
              QStringLiteral("scena scritta in %1").arg(path));
    }
    const float savedReach = m_mw->m_scene.volumeReach;
    const QColor savedCol1 = m_mw->m_scene.volume.col1;
    if (!loadSurface(kSphere)) return;
    check(!m_mw->m_scene.volume.enabled && !gl->isVolumeEnabled() && m_mw->m_scene.volume.code.isEmpty(),
          QStringLiteral("dopo una superficie il volume e' spento e vuoto"));
    m_discardOnPrompt = true;
    const bool loaded = m_mw->loadSceneFile(path);
    m_discardOnPrompt = false;
    wait(400);
    check(loaded && m_mw->m_scene.volume.enabled && gl->volumeShown() && gl->volumeCode() == animated
              && std::abs(gl->volumeReach() - savedReach) < 1e-3f && m_mw->m_scene.volume.col1 == savedCol1
              && gl->isVolumeAnimating(),
          QStringLiteral("load della scena: il volume torna, acceso, animato, coi suoi cursori e colori"));
    check(!m_mw->hasUnsavedWork(), QStringLiteral("scena appena aperta: niente lavoro da salvare"));
    // La scena riaperta senza il volume, per confronto con le immagini col volume.
    gl->setVolumeEnabled(false);
    shot(QStringLiteral("scene-volume-reloaded-off.png"));
    gl->setVolumeEnabled(true);
    // Un cursore del volume: lavoro da salvare.
    m_mw->m_volumeDensitySlider->setValue(150);
    wait(100);
    check(m_mw->hasUnsavedWork(), QStringLiteral("Density cambiata: lavoro da salvare"));
    m_mw->m_volumeDensitySlider->setValue(100);
    wait(100);

    // Col bersaglio Volume, selezionando il toro (chiuso) il dock mostra il volume
    // del toro, spento, e quello della scena resta; di nuovo l'ambiente, il suo.
    // (Una superficie aperta: runMeshVolumeScenarios.)
    radio->click();
    wait(100);
    m_mw->selectSceneObjectFromUi(1);
    wait(200);
    const bool onTorus = m_mw->editingVolume() && radio->isChecked() && !ui->chkBoxTexture->isChecked()
                         && !gl->objectVolumeEnabled(1) && gl->volumeShown();
    m_mw->selectSceneObjectFromUi(0);
    wait(200);
    check(onTorus && m_mw->editingVolume() && ui->chkBoxTexture->isChecked() && m_mw->m_scene.volume.enabled
              && gl->volumeShown(),
          QStringLiteral("col Volume, selezionando il toro il dock mostra il suo volume, spento (%1); quello della "
                         "scena resta (%2 %3), e con l'ambiente torna il suo")
              .arg(onTorus).arg(m_mw->m_scene.volume.enabled).arg(gl->volumeShown()));

    // CAMBIO DI SPAZIO: in H3 e in S3 il volume resta e si disegna (da dentro;
    // scelte dell'utente, 2026-12-06), il bersaglio Volume resta.
    for (Space space : { Space::SpaceH3, Space::SpaceS3, Space::Space3D }) {
        const QString name = space == Space::SpaceH3 ? QStringLiteral("H3")
                           : space == Space::SpaceS3 ? QStringLiteral("S3") : QStringLiteral("R3");
        m_mw->switchSceneSpace(space);
        wait(300);
        check(m_mw->m_sceneSpace == space && radio->isVisibleTo(ui->panelBackgroundTarget) && m_mw->editingVolume()
                  && gl->volumeShown() && gl->volumeError().isEmpty(),
              QStringLiteral("cambio di spazio in %1: il radio Volume resta, il volume si disegna e compila (%2)")
                  .arg(name, gl->volumeError()));
    }

    // LE TEXTURE DELLA LIBRARY (Textures > Volumes): scelte col Volume, e
    // rifiutate da un altro bersaglio.
    {
        const auto volumeIndex = [this](const QString &name) {
            const QList<LibraryItem> &all = m_mw->m_libraryManager.m_textures;
            for (int i = 0; i < all.size(); ++i)
                if (all[i].isVolume && all[i].name == name) return i;
            return -1;
        };
        const int nebula = volumeIndex(QStringLiteral("Nebula"));
        const int corona = volumeIndex(QStringLiteral("Corona Glow and Stars"));
        check(nebula >= 0 && corona >= 0,
              QStringLiteral("in Library > Textures > Volumes: Nebula e Corona Glow and Stars"));
        if (nebula >= 0 && corona >= 0) {
            // IL BERSAGLIO SEGUE LA TEXTURE (richiesta dell'utente, 2026-12-06):
            // col bersaglio Background il clic su Nebula nella Library passa al
            // Volume e la mette li', senza avvisi; lo sfondo resta. Una texture
            // procedurale riporta il bersaglio sullo sfondo, e va li'.
            // La voce che la Library evidenzia (selezionata e corrente), col
            // ramo: lo stesso nome puo' stare in Volumes e nelle procedurali
            // (Corona Glow and Stars; segnalato dall'utente, 2026-12-07).
            const auto focused = [&]() {
                const QTreeWidgetItem *item = ui->treeTextures->currentItem();
                const QVariant v = item ? item->data(0, Qt::UserRole + 1) : QVariant();
                if (!v.isValid() || !item->isSelected()) return QString();
                const LibraryItem &tex = m_mw->m_libraryManager.getTexture(v.toInt());
                return tex.isVolume ? tex.name + QStringLiteral(" (Volumes)") : tex.name;
            };
            ui->radioBackground->click();
            wait(200);
            m_lastPopup.clear();
            const QString bgBefore = m_mw->m_scene.bgTextureCode;
            selectTexture(nebulaFile);
            check(m_mw->editingVolume() && radio->isChecked() && m_lastPopup.isEmpty()
                      && m_mw->m_scene.bgTextureCode == bgBefore && m_mw->m_scene.volume.libName == QLatin1String("Nebula")
                      && m_mw->m_scene.volume.enabled && gl->volumeShown(),
                  QStringLiteral("Nebula dalla Library col bersaglio Background: il bersaglio passa al Volume e Nebula ci "
                                 "va, lo sfondo resta (%1)").arg(m_lastPopup));
            // IL FOCUS (segnalazione dell'utente, 2026-12-07): la voce cliccata
            // resta evidenziata anche se il bersaglio cambia sotto di lei.
            check(focused() == QLatin1String("Nebula (Volumes)"),
                  QStringLiteral("e la Library evidenzia Nebula (%1)").arg(focused()));
            if (!procFile.isEmpty()) {
                selectTexture(procFile);
                check(m_mw->editingBackground() && ui->radioBackground->isChecked() && !radio->isChecked()
                          && m_mw->m_scene.bgTextureCode == procCode && m_mw->m_scene.volume.libName == QLatin1String("Nebula"),
                      QStringLiteral("poi una procedurale dalla Library: il bersaglio torna Background e la texture va "
                                     "sullo sfondo, il volume resta Nebula"));
                check(focused() == procName,
                      QStringLiteral("e la Library evidenzia la procedurale, %1 (%2)").arg(procName, focused()));
                // DA BACKGROUND A VOLUME COI RADIO (segnalazione dell'utente,
                // 2026-12-07): la voce dello sfondo non resta evidenziata. Col
                // volume acceso la sua, col volume spento nessuna.
                radio->click();
                wait(200);
                const QString withVolume = focused();
                ui->chkBoxTexture->click();   // volume spento
                wait(200);
                ui->radioBackground->click();
                wait(200);
                const QString onBackground = focused();
                radio->click();
                wait(200);
                const QString withoutVolume = focused();
                const bool volumeOff = !m_mw->m_scene.volume.enabled;
                m_mw->handleTextureSelection(nebula);
                wait(600);
                check(withVolume == QLatin1String("Nebula (Volumes)") && onBackground == procName && volumeOff
                          && withoutVolume.isEmpty(),
                      QStringLiteral("da Background (%1) a Volume col radio: col volume acceso la Library evidenzia "
                                     "Nebula (%2), col volume spento nessuna voce (%3)")
                          .arg(onBackground, withVolume, withoutVolume));
                ui->radioBackground->click();
                wait(200);
                // Lo sfondo di nuovo spento: le immagini che seguono lo vogliono vuoto.
                if (ui->chkBoxTexture->isChecked()) ui->chkBoxTexture->click();
                wait(200);
            }
            radio->click();
            wait(200);
            // IL FOCUS DELLA LIBRARY (segnalazione dell'utente, 2026-12-07): col
            // bersaglio Volume la voce evidenziata e' la texture del volume, come
            // con Background quella dello sfondo.
            {
                const QString fromRadio = focused();
                ui->radioBackground->click();
                wait(200);
                radio->click();
                wait(200);
                const QString again = focused();
                check(fromRadio == QLatin1String("Nebula (Volumes)") && again == QLatin1String("Nebula (Volumes)"),
                      QStringLiteral("clic su Volume col volume Nebula: la Library evidenzia Nebula (%1; da Background: %2)")
                          .arg(fromRadio, again));
                const int previous = nebula;
                m_mw->handleTextureSelection(corona);
                wait(600);
                ui->radioBackground->click();
                wait(200);
                radio->click();
                wait(200);
                check(focused() == QLatin1String("Corona Glow and Stars (Volumes)"),
                      QStringLiteral("dopo Corona Glow and Stars, Background e di nuovo Volume: la Library la evidenzia (%1)")
                          .arg(focused()));
                m_mw->handleTextureSelection(previous);
                wait(600);
            }
            for (int idx : { nebula, corona }) {
                const LibraryItem item = m_mw->m_libraryManager.getTexture(idx);
                m_mw->handleTextureSelection(idx);
                wait(600);
                const QString name = item.name;
                check(m_mw->m_scene.volume.enabled && m_mw->m_scene.volume.libName == name
                          && m_mw->m_scene.volume.code == item.scriptCode && gl->volumeShown()
                          && gl->volumeError().isEmpty() && m_mw->m_scene.volume.col1 == QColor(item.color1),
                      QStringLiteral("%1 col Volume: nel volume, coi suoi colori, compila (%2)").arg(name, gl->volumeError()));
                const QString file = QStringLiteral("scene-volume-%1").arg(name.toLower().replace(QLatin1Char(' '), QLatin1Char('-')));
                shot(file + QStringLiteral(".png"));
                m_lines.append(QStringLiteral("   %1: %2 ms per fotogramma").arg(name).arg(frameMs(10), 0, 'f', 1));
                // Dentro: la camera vola verso il centro della scena.
                gl->setCameraPos(QVector3D(0.0f, 0.0f, 1.2f));
                shot(file + QStringLiteral("-inside.png"));
                gl->setCameraPos(QVector3D(0.0f, 0.0f, 4.0f));
            }
        }
    }

    // ORTOGONALE COL VOLUME (scelta dell'utente, 2026-12-05): si taglia al piano
    // della camera come in prospettiva, cosi' il gas vela tutto cio' che si
    // vede (prima gli spigoli del reticolo dietro la camera restavano righe
    // nette sopra le nubi). Il toro dietro la camera: senza volume si vede,
    // col volume no.
    {
        const auto greenPoints = [](const QImage &img) {
            int n = 0;
            for (int y = 0; y < img.height(); y += 4)
                for (int x = 0; x < img.width(); x += 4) {
                    const QColor c = img.pixelColor(x, y);
                    if (c.green() > c.red() + 40 && c.green() > c.blue() + 40) ++n;
                }
            return n;
        };
        gl->setSceneLattice(true);
        m_mw->refreshLatticeControls();
        gl->setProjectionMode(GLWidget::Ortho4D);
        m_mw->updateProjectionButtonText();
        wait(200);
        const int front = greenPoints(shot(QStringLiteral("scene-volume-ortho.png")));
        // La camera oltre il toro, che le resta alle spalle.
        gl->setCameraPos(QVector3D(0.0f, 0.0f, -3.0f));
        wait(200);
        const int behindOn = greenPoints(shot(QStringLiteral("scene-volume-ortho-behind.png")));
        gl->setVolumeEnabled(false);
        const int behindOff = greenPoints(shot(QStringLiteral("scene-volume-ortho-behind-off.png")));
        gl->setVolumeEnabled(true);
        check(front > 1000 && behindOff > 1000 && behindOn < 50,
              QStringLiteral("Orthogonal: il toro davanti si vede (%1), dietro la camera senza volume si vede (%2), "
                             "col volume no (%3)").arg(front).arg(behindOff).arg(behindOn));
        gl->setCameraPos(QVector3D(0.0f, 0.0f, 4.0f));
        gl->setProjectionMode(GLWidget::Perspective4D);
        m_mw->updateProjectionButtonText();
        gl->setSceneLattice(false);
        m_mw->refreshLatticeControls();
        wait(200);
    }

    // IL VOLUME IN H3 E IN S3 (scelte dell'utente, 2026-12-06): da dentro i
    // raggi sono geodetiche, p sono le coordinate delle posizioni degli oggetti
    // (in S3 due carte sfumate all'equatore); da fuori il gas si guarda nel
    // modello, come gli oggetti.
    {
        radio->click();
        wait(100);
        const auto volumeIndex = [this](const QString &name) {
            const QList<LibraryItem> &all = m_mw->m_libraryManager.m_textures;
            for (int i = 0; i < all.size(); ++i)
                if (all[i].isVolume && all[i].name == name) return i;
            return -1;
        };
        // LE TEXTURE DELLA LIBRARY nei due spazi, col toro: compilano (le stelle
        // di Corona Glow and Stars passano dal raggio curvo), e le immagini per
        // l'occhio. In S3 anche dall'antipodo del centro, dove si incontrano le
        // due carte (nessun nodo a raggiera).
        for (Space space : { Space::SpaceH3, Space::SpaceS3 }) {
            const QString sp = space == Space::SpaceH3 ? QStringLiteral("h3") : QStringLiteral("s3");
            m_mw->switchSceneSpace(space);
            wait(300);
            for (const QString &name : { QStringLiteral("Nebula"), QStringLiteral("Corona Glow and Stars") }) {
                const int idx = volumeIndex(name);
                if (idx < 0) continue;
                m_mw->handleTextureSelection(idx);
                wait(600);
                check(m_mw->m_scene.volume.libName == name && gl->volumeShown() && gl->volumeError().isEmpty(),
                      QStringLiteral("%1 in %2: si disegna, compila (%3)").arg(name, sp.toUpper(), gl->volumeError()));
                const QString file = QStringLiteral("scene-volume-%1-%2")
                                         .arg(sp, name.toLower().replace(QLatin1Char(' '), QLatin1Char('-')));
                shot(file + QStringLiteral(".png"));
                m_lines.append(QStringLiteral("   %1 in %2: %3 ms per fotogramma")
                                   .arg(name, sp.toUpper()).arg(frameMs(10), 0, 'f', 1));
                if (space == Space::SpaceS3) {
                    const double far = M_PI * gl->curvatureRadius() * 0.95;
                    gl->setCurvedCameraLookAt(QVector3D(0.0f, 0.0f, float(far)), QVector3D(0.0f, 0.0f, 0.0f),
                                              QVector3D(0.0f, 1.0f, 0.0f), 0.0f);
                    shot(file + QStringLiteral("-antipode.png"));
                    gl->setCurvedCamera(gl->curvedStartCamera());
                }
            }
            // DA FUORI il gas si vede nel modello (l'utente, 2026-12-06: "nello
            // spazio il gas c'e', si dovrebbe vedere anche da fuori"): le due
            // texture compilano (le stelle lungo la colonna) e cambiano
            // l'immagine; le immagini per l'occhio.
            const QList<int> outside = space == Space::SpaceH3 ? QList<int>{ GLWidget::Ortho4D }
                                                               : QList<int>{ GLWidget::PerspectiveWide4D, GLWidget::Ortho4D };
            for (int mode : outside) {
                const QString view = mode == GLWidget::Ortho4D ? QStringLiteral("orthogonal") : QStringLiteral("stereographic");
                gl->setProjectionMode(mode);
                m_mw->updateProjectionButtonText();
                wait(300);
                gl->setVolumeEnabled(false);
                const QImage off = shot(QStringLiteral("scene-volume-%1-%2-off.png").arg(sp, view));
                gl->setVolumeEnabled(true);
                for (const QString &name : { QStringLiteral("Nebula"), QStringLiteral("Corona Glow and Stars") }) {
                    const int idx = volumeIndex(name);
                    if (idx < 0) continue;
                    m_mw->handleTextureSelection(idx);
                    wait(600);
                    const QImage on = shot(QStringLiteral("scene-volume-%1-%2-%3.png")
                                               .arg(sp, view, name.toLower().replace(QLatin1Char(' '), QLatin1Char('-'))));
                    const QString error = gl->volumeError();
                    const bool shown = gl->volumeShown();
                    const int changed = differing(on, off);
                    check(shown && error.isEmpty() && m_mw->m_scene.volume.enabled && changed > 1000,
                          QStringLiteral("%1 in %2, vista da fuori (%3): il volume si disegna nel modello "
                                         "(%4 punti cambiati, %5 ms per fotogramma) %6")
                              .arg(name, sp.toUpper(), view).arg(changed).arg(frameMs(10), 0, 'f', 1).arg(error));
                }
            }
            gl->setProjectionMode(GLWidget::Perspective4D);
            m_mw->updateProjectionButtonText();
            wait(300);
            check(gl->volumeShown() && gl->volumeError().isEmpty(),
                  QStringLiteral("%1, di nuovo Perspective: il volume di dentro").arg(sp.toUpper()));
        }

        // LO STESSO GAS DAI TRE SPAZI. Un volume fermo, nessun oggetto, la
        // camera nel centro della scena rivolta verso -z: dal centro i raggi
        // sono radiali e la carta del gas e' quella di R3, quindi le immagini
        // quasi coincidono (le fette di R3 sono piani, quelle curve distanze
        // lungo il raggio: si confronta il centro della vista). In S3, con la
        // portata 4 (1 raggio), solo la carta del centro, e la nebbia spenta.
        // I controlli: la camera di H3 girata indietro vede un altro gas, e
        // senza volume l'immagine e' un'altra.
        const QString still = QStringLiteral(
            "vec4 volume(vec3 p) {\n"
            "    float n = vol_fbm(p * 0.9, 4);\n"
            "    float dens = smoothstep(0.4, 0.7, n);\n"
            "    vec3 col = mix(vec3(0.2, 0.4, 1.0), vec3(1.0, 0.5, 0.2), vol_fbm(p * 0.5 + 3.0, 3));\n"
            "    return vec4(col * dens * 0.25, dens * 0.3);\n"
            "}\n");
        m_mw->switchSceneSpace(Space::Space3D);
        wait(300);
        m_mw->applyVolumeScript(still);
        while (gl->objectCount() > 1) m_mw->removeSceneObject(gl->objectCount() - 1);
        m_mw->m_volumeScaleSlider->setValue(100);
        m_mw->m_volumeDensitySlider->setValue(100);
        m_mw->m_volumeReachSlider->setValue(30);   // 2 * 100^0.15 = 3.98
        gl->setCameraPos(QVector3D(0.0f, 0.0f, 0.001f));
        const QImage r3 = shot(QStringLiteral("scene-volume-centre-r3.png"));
        gl->setVolumeEnabled(false);
        const QImage r3off = shot(QStringLiteral("scene-volume-centre-r3-off.png"));
        gl->setVolumeEnabled(true);
        const auto meanDiff = [](const QImage &a, const QImage &b) {
            if (a.size() != b.size() || a.isNull()) return 1e9;
            double sum = 0.0;
            int n = 0;
            for (int y = a.height() / 4; y < 3 * a.height() / 4; y += 2)
                for (int x = a.width() / 4; x < 3 * a.width() / 4; x += 2) {
                    const QRgb p = a.pixel(x, y), q = b.pixel(x, y);
                    sum += std::abs(qRed(p) - qRed(q)) + std::abs(qGreen(p) - qGreen(q)) + std::abs(qBlue(p) - qBlue(q));
                    n += 3;
                }
            return n > 0 ? sum / n : 1e9;
        };
        m_mw->switchSceneSpace(Space::SpaceH3);
        wait(300);
        gl->setCurvedCamera(Space4::Matrix::identity());
        const QImage h3 = shot(QStringLiteral("scene-volume-centre-h3.png"));
        gl->setCurvedCamera(gl->curvedGeometry().rotation({ 0.0, 1.0, 0.0 }, M_PI));
        const QImage h3back = shot(QStringLiteral("scene-volume-centre-h3-back.png"));
        m_mw->switchSceneSpace(Space::SpaceS3);
        wait(300);
        gl->setSphericalFogDensity(0.0);
        gl->setCurvedCamera(Space4::Matrix::identity());
        const QImage s3 = shot(QStringLiteral("scene-volume-centre-s3.png"));
        const double dH3 = meanDiff(r3, h3), dS3 = meanDiff(r3, s3), dBack = meanDiff(r3, h3back);
        const double dOff = meanDiff(r3, r3off);
        check(dH3 < 4.0 && dS3 < 4.0 && dBack > 3.0 * std::max(dH3, dS3) && dOff > 3.0 * std::max(dH3, dS3),
              QStringLiteral("dal centro lo stesso gas in R3, H3 e S3: scarto medio H3 %1, S3 %2 (su 255); "
                             "H3 girata indietro %3, senza volume %4")
                  .arg(dH3, 0, 'f', 2).arg(dS3, 0, 'f', 2).arg(dBack, 0, 'f', 2).arg(dOff, 0, 'f', 2));

        // DA FUORI, UN GAS UNIFORME DI SOLA LUCE (scelte dell'utente,
        // 2026-12-06): la luce di un pixel e' e * Density * (il gas della sua
        // colonna, in raggi) * raggio / Scale, e il gas della colonna e' quello
        // della scelta: in H3 2 raggi per unita' del modello (4 h, h la mezza
        // corda della palla), nelle due palle 1 (2 h), nella stereografica la
        // lunghezza vera fino al far F, (4 / k) atan(F / k), k = sqrt(1 + rho^2).
        // Si misura la differenza con l'immagine senza volume in punti noti del
        // modello (la proiezione ortogonale li porta sullo schermo), e fuori
        // dalle palle niente. Senza reticolo, senza oggetti; e e' scelto perche'
        // il centro arrivi a 150 su 255.
        struct Probe { QVector2D m; double gas; };
        const auto measure = [&](const QString &name, double centreGas, const QList<Probe> &probes) {
            // Il raggio dello spazio di adesso (H3 e S3 partono da raggi diversi).
            const double perRadius = double(gl->volumeDensity()) * gl->curvatureRadius() / double(gl->volumeScale());
            const double e = 150.0 / 255.0 / (centreGas * perRadius);
            m_mw->applyVolumeScript(QStringLiteral("vec4 volume(vec3 p) { return vec4(vec3(%1), 0.0); }\n")
                                        .arg(e, 0, 'g', 9));
            wait(400);
            const QImage on = shot(QStringLiteral("scene-volume-uniform-%1.png").arg(name));
            gl->setVolumeEnabled(false);
            const QImage off = shot(QStringLiteral("scene-volume-uniform-%1-off.png").arg(name));
            gl->setVolumeEnabled(true);
            QStringList got;
            bool good = !on.isNull() && on.size() == off.size() && gl->volumeError().isEmpty();
            for (const Probe &pr : probes) {
                const QVector3D ndc = gl->m_projection.map(QVector3D(pr.m.x(), pr.m.y(), 0.0f));
                const int px = int(std::lround((ndc.x() + 1.0) * 0.5 * on.width()));
                const int py = int(std::lround((1.0 - ndc.y()) * 0.5 * on.height()));
                double diff = 0.0;
                int n = 0;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int x = std::clamp(px + dx, 0, on.width() - 1), y = std::clamp(py + dy, 0, on.height() - 1);
                        diff += qGreen(on.pixel(x, y)) - qGreen(off.pixel(x, y));
                        ++n;
                    }
                diff /= std::max(n, 1);
                const double want = 255.0 * e * pr.gas * perRadius;
                good = good && std::abs(diff - want) <= 3.0 + 0.03 * want;
                got << QStringLiteral("%1 atteso %2").arg(diff, 0, 'f', 1).arg(want, 0, 'f', 1);
            }
            check(good, QStringLiteral("%1 da fuori, gas uniforme: %2").arg(name, got.join(QStringLiteral(", "))));
        };
        const auto halfChord = [](double rho) { return rho < 1.0 ? std::sqrt(1.0 - rho * rho) : 0.0; };
        // H3 Orthogonal, la camera a 3 raggi dal centro: tutta la palla.
        m_mw->switchSceneSpace(Space::SpaceH3);
        wait(300);
        gl->setSceneLattice(false);
        gl->setCurvedCameraLookAt(QVector3D(0.0f, 0.0f, float(3.0 * gl->curvatureRadius())), QVector3D(),
                                  QVector3D(0.0f, 1.0f, 0.0f), 0.0f);
        gl->setProjectionMode(GLWidget::Ortho4D);
        m_mw->updateProjectionButtonText();
        wait(300);
        {
            QList<Probe> probes;
            for (double rho : { 0.0, 0.5, 0.8, 1.03 })
                probes.append({ QVector2D(0.0f, float(rho)), 4.0 * halfChord(rho) });
            probes.append({ QVector2D(-0.6f, 0.0f), 4.0 * halfChord(0.6) });
            measure(QStringLiteral("H3 Orthogonal"), 4.0, probes);
        }
        // S3: Stereographic con la camera nel centro (la finestra mostra |m| fino
        // a 0.17 circa), e Orthogonal, le due palle.
        m_mw->switchSceneSpace(Space::SpaceS3);
        wait(300);
        gl->setSceneLattice(false);
        gl->setCurvedCamera(Space4::Matrix::identity());
        gl->setProjectionMode(GLWidget::PerspectiveWide4D);
        m_mw->updateProjectionButtonText();
        wait(300);
        {
            const double far = 1.0 / std::abs(double(gl->m_projection(2, 2)));
            const auto gas = [far](double rho) {
                const double k = std::sqrt(1.0 + rho * rho);
                return 4.0 / k * std::atan(far / k);
            };
            QList<Probe> probes;
            for (double rho : { 0.0, 0.1 }) probes.append({ QVector2D(0.0f, float(rho)), gas(rho) });
            probes.append({ QVector2D(0.12f, 0.0f), gas(0.12) });
            measure(QStringLiteral("S3 Stereographic"), gas(0.0), probes);
        }
        gl->setProjectionMode(GLWidget::Ortho4D);
        m_mw->updateProjectionButtonText();
        wait(300);
        {
            const float c = float(GLWidget::kS3ChartBallCentre);
            QList<Probe> probes;
            for (double rho : { 0.0, 0.5, 0.8 }) probes.append({ QVector2D(-c, float(rho)), 2.0 * halfChord(rho) });
            probes.append({ QVector2D(c, 0.6f), 2.0 * halfChord(0.6) });
            probes.append({ QVector2D(0.0f, 0.0f), 0.0 });   // fra le due palle
            measure(QStringLiteral("S3 Orthogonal"), 2.0, probes);
        }
        gl->setProjectionMode(GLWidget::Perspective4D);
        m_mw->updateProjectionButtonText();
        m_mw->switchSceneSpace(Space::Space3D);
        wait(300);
    }

    runObjectVolumeScenarios();
    runObjectVolumePairScenarios();
    runObjectVolumeOpenScenarios();
    runMeshVolumeScenarios();
    runCurvedObjectVolumeScenarios();
    runVolumeSolidChecks();

    // NEW: il volume se ne va.
    newScene();
    check(!m_mw->m_scene.volume.enabled && !gl->isVolumeEnabled() && m_mw->m_scene.volume.code.isEmpty()
              && !m_mw->editingVolume(),
          QStringLiteral("NEW: volume spento e vuoto, bersaglio non piu' Volume"));
}

// IL VOLUME DENTRO UN OGGETTO (scelta dell'utente, 2026-12-11; per ora R3 e
// ray marching): il gas solo dove il campo dell'oggetto e' negativo, fissato
// all'oggetto. Una sfera di ray marching di raggio 1 resa trasparente, la
// camera a 4 dal centro: col volume dell'oggetto cambiano i pixel del suo
// disco, e nessuno fuori; spostata la sfera, il gas va con lei; da dentro la
// sfera, opaca, il gas c'e'; col volume della scena acceso insieme, si sommano.
void ScenarioTest::runObjectVolumeScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    m_lines.append(QStringLiteral("-- il volume dentro un oggetto --"));
    if (!buildScene(false, { QStringLiteral("surfaces/Implicit/3D/Sphere.json") })) return;
    m_mw->selectSceneObject(1);
    gl->setObjectPosition(QVector3D());
    gl->setObjectScale(1.0f);
    gl->setNutationSpeed(0.0f);
    gl->setPrecessionSpeed(0.0f);
    gl->setSpinSpeed(0.0f);
    if (gl->isObjectRotating(1)) m_mw->onStopClicked();
    gl->setCameraPos(QVector3D(0.0f, 0.0f, 4.0f));
    gl->setCameraYaw(0.0f);
    gl->setCameraPitch(0.0f);
    gl->setCameraRoll(0.0f);

    // L'INTERFACCIA: col bersaglio Volume e la sfera selezionata il volume e'
    // il suo. Radio, casella, cursori (Scale e Density suoi, Reach e Quality
    // della scena, con l'ambiente), Library, dock Script e suo orologio,
    // master, selezione, Save e load, lavoro da salvare.
    {
        Ui::MainWindow *ui = m_mw->ui;
        QRadioButton *radio = m_mw->m_radioVolume;
        const auto rowShown = [&](QSlider *slider) { return slider->parentWidget()->isVisibleTo(m_mw->m_volumePanel); };
        const bool radioThere = radio->isVisibleTo(ui->panelBackgroundTarget);
        radio->click();
        wait(150);
        check(radioThere && m_mw->editingVolume() && rowShown(m_mw->m_volumeScaleSlider)
                  && rowShown(m_mw->m_volumeDensitySlider) && !rowShown(m_mw->m_volumeReachSlider)
                  && !rowShown(m_mw->m_volumeQualitySlider) && !ui->chkBoxTexture->isChecked(),
              QStringLiteral("sfera di ray marching selezionata: il radio Volume c'e'; Scale e Density, non Reach e "
                             "Quality (della scena); la casella senza spunta"));
        ui->chkBoxTexture->click();
        wait(250);
        check(m_mw->m_scene.volume.enabled && gl->objectVolumeShown(1) && !gl->isVolumeEnabled(),
              QStringLiteral("casella: il volume della sfera si disegna, quello della scena resta spento (%1)")
                  .arg(gl->objectVolumeError(1)));
        QString nebulaFile;
        for (const LibraryItem &it : m_mw->m_libraryManager.m_textures)
            if (it.isVolume && it.name == QLatin1String("Nebula")) nebulaFile = it.filePath;
        if (!nebulaFile.isEmpty()) {
            selectTexture(QDir::fromNativeSeparators(nebulaFile).section(QLatin1Char('/'), -3));
            wait(400);
            check(m_mw->m_scene.volume.libName == QLatin1String("Nebula")
                      && gl->m_objects[1]->volume.code == m_mw->m_scene.volume.code && gl->objectVolumeShown(1)
                      && !gl->isVolumeEnabled(),
                  QStringLiteral("Nebula dalla Library con la sfera selezionata: nel suo volume, compila (%1)")
                      .arg(gl->objectVolumeError(1)));
            // NEBULA DENTRO UNA SFERA DI RAGGIO 1, vista da dentro (2026-12-11):
            // fatta per riempire una scena, a Scale 1 se ne vedeva un frammento
            // buio (scarto medio 1 su 765); con un'unita' dell'oggetto per 10 di
            // p la sfera contiene la nebulosa intera.
            {
                gl->setCameraPos(QVector3D(0.0f, 0.0f, 0.3f));
                gl->setObjectVolumeEnabled(1, false);
                wait(250);
                const QImage a = gl->grabFramebuffer();
                gl->setObjectVolumeEnabled(1, true);
                wait(250);
                const QImage b = gl->grabFramebuffer();
                b.save(m_outDir + QStringLiteral("/object-volume-nebula-inside.png"));
                double sum = 0.0;
                int n = 0;
                for (int y = 0; y < a.height(); y += 4)
                    for (int x = 0; x < a.width(); x += 4, ++n) {
                        const QColor p = a.pixelColor(x, y), q = b.pixelColor(x, y);
                        sum += std::abs(p.red() - q.red()) + std::abs(p.green() - q.green()) + std::abs(p.blue() - q.blue());
                    }
                const double mean = n ? sum / n : 0.0;
                check(mean > 20.0, QStringLiteral("Nebula dentro la sfera di raggio 1, a Scale 1, vista da dentro: si vede "
                                                  "(scarto medio %1 su 765)").arg(mean, 0, 'f', 1));
                gl->setCameraPos(QVector3D(0.0f, 0.0f, 4.0f));
            }
        }
        const QString pulsing = QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0, 1.5 + sin(t), 0.0, 0.5); }");
        setScriptMode(MainWindow::ScriptModeTexture);
        m_mw->setScriptText(MainWindow::SlotVolumeTexture, pulsing);
        m_mw->updateScriptButtonText();
        // Nebula e' animata: il tasto dice prima Stop (ferma il suo orologio), poi Run.
        if (ui->btnRunCurrentScript->text().startsWith(QLatin1String("Stop"))) {
            ui->btnRunCurrentScript->click();
            wait(150);
            m_mw->updateScriptButtonText();
        }
        const QString runState = QStringLiteral("tasto \"%1\" %2, editor %3")
                                     .arg(ui->btnRunCurrentScript->text())
                                     .arg(ui->btnRunCurrentScript->isEnabled() ? 1 : 0)
                                     .arg(ui->txtScriptEditor->toPlainText() == pulsing ? 1 : 0);
        ui->btnRunCurrentScript->click();
        wait(300);
        const float t0 = gl->objectVolumeTime(1);
        wait(400);
        check(gl->m_objects[1]->volume.code == pulsing && gl->objectVolumeAnimating(1) && gl->objectVolumeTime(1) > t0
                  && !gl->volumeShown(),
              QStringLiteral("Run del dock Script: il codice nel volume della sfera (%3), il suo orologio gira (%1 -> "
                             "%2 s); il volume della scena non si disegna")
                  .arg(t0).arg(gl->objectVolumeTime(1)).arg(gl->m_objects[1]->volume.code == pulsing) + QStringLiteral(" [") + runState + QStringLiteral("]"));
        if (m_mw->m_btnStart->text().toUpper() == QLatin1String("STOP")) m_mw->m_btnStart->click();
        else m_mw->performMasterStop();
        wait(150);
        const bool stopped = !gl->objectVolumeAnimating(1);
        m_mw->m_btnStart->click();
        wait(200);
        check(stopped && gl->objectVolumeAnimating(1),
              QStringLiteral("master STOP ferma l'orologio del volume della sfera, START lo riaccende"));

        // La selezione: l'ambiente col suo volume (spento) e Reach e Quality;
        // di nuovo la sfera, col suo.
        m_mw->selectSceneObjectFromUi(0);
        wait(200);
        const bool envView = m_mw->editingVolume() && !ui->chkBoxTexture->isChecked() && rowShown(m_mw->m_volumeReachSlider)
                             && m_mw->scriptText(MainWindow::SlotVolumeTexture).isEmpty();
        m_mw->selectSceneObjectFromUi(1);
        wait(200);
        const bool sphereView = m_mw->editingVolume() && ui->chkBoxTexture->isChecked()
                                && m_mw->scriptText(MainWindow::SlotVolumeTexture) == pulsing && gl->objectVolumeShown(1)
                                && gl->objectVolumeAnimating(1);
        check(envView && sphereView,
              QStringLiteral("selezione: l'ambiente mostra il suo volume, spento, con Reach (%1); la sfera di nuovo il "
                             "suo, acceso e animato (%2)").arg(envView).arg(sphereView));

        volumeZoomChecks();

        // Save della scena: il volume nel record della sfera, senza Reach; nessuno nell'ambiente.
        PresetSerializer::MotionRunState run;
        const QJsonObject scene = m_mw->m_presetSerializer->buildSceneJson(QStringLiteral("Object Volume"), run, false);
        const QJsonObject envVol = scene.value(QStringLiteral("environment")).toObject().value(QStringLiteral("volume")).toObject();
        const QJsonObject objVol = scene.value(QStringLiteral("objects")).toArray().at(0).toObject()
                                       .value(QStringLiteral("record")).toObject().value(QStringLiteral("volume")).toObject();
        check(objVol.value(QStringLiteral("enabled")).toBool() && objVol.value(QStringLiteral("code")).toString() == pulsing
                  && !objVol.contains(QStringLiteral("reach")) && !envVol.value(QStringLiteral("enabled")).toBool(),
              QStringLiteral("Save della scena: il volume nel record della sfera (acceso, codice, senza Reach), "
                             "nessuno nell'ambiente"));
        const QString path = m_outDir + QStringLiteral("/object-volume.json");
        {
            QFile f(path);
            f.open(QIODevice::WriteOnly);
            f.write(QJsonDocument(scene).toJson());
        }
        m_discardOnPrompt = true;
        const bool loaded = m_mw->loadSceneFile(path);
        m_discardOnPrompt = false;
        wait(500);
        const bool back = loaded && gl->objectCount() == 2 && gl->m_objects[1]->volume.enabled
                          && gl->m_objects[1]->volume.code == pulsing && gl->objectVolumeAnimating(1)
                          && !gl->isVolumeEnabled();
        check(back && !m_mw->hasUnsavedWork(),
              QStringLiteral("load della scena: il volume della sfera torna acceso e animato, quello della scena "
                             "spento; niente lavoro da salvare (%1)").arg(back));
        m_mw->selectSceneObjectFromUi(1);
        wait(150);
        if (!m_mw->editingVolume()) radio->click();
        wait(100);
        m_mw->m_volumeDensitySlider->setValue(150);
        wait(100);
        check(m_mw->hasUnsavedWork() && std::abs(gl->m_objects[1]->volume.density - m_mw->m_scene.volume.density) < 1e-6f,
              QStringLiteral("Density della sfera cambiata: nel suo volume, e lavoro da salvare"));
        m_mw->m_volumeDensitySlider->setValue(100);
        // Spento per le prove del motore qui sotto.
        ui->chkBoxTexture->click();
        wait(150);
        m_mw->selectSceneObject(1);
        gl->setObjectPosition(QVector3D());
        gl->setCameraPos(QVector3D(0.0f, 0.0f, 4.0f));
        gl->setCameraYaw(0.0f);
        gl->setCameraPitch(0.0f);
        gl->setCameraRoll(0.0f);
        gl->setSpinSpeed(0.0f);
        if (gl->isObjectRotating(1)) m_mw->onStopClicked();
    }

    gl->setAlpha(0.25f);
    const auto shot = [&](const QString &file) {
        wait(250);
        const QImage img = gl->grabFramebuffer();
        img.save(m_outDir + QLatin1Char('/') + file);
        return img;
    };
    // I punti (a passo 4) che cambiano fra due immagini, dentro un disco di
    // raggio rIn attorno a c e fuori da quello di raggio rOut (pixel).
    struct Changed {
        int inside = 0, outside = 0;
    };
    const auto changed = [](const QImage &a, const QImage &b, const QPointF &c, double rIn, double rOut) {
        Changed n;
        if (a.size() != b.size()) return n;
        for (int y = 0; y < a.height(); y += 4)
            for (int x = 0; x < a.width(); x += 4) {
                const QColor p = a.pixelColor(x, y), q = b.pixelColor(x, y);
                const int d = std::abs(p.red() - q.red()) + std::abs(p.green() - q.green()) + std::abs(p.blue() - q.blue());
                if (d < 30) continue;
                const double r = std::hypot(x - c.x(), y - c.y());
                if (r < rIn) ++n.inside;
                else if (r > rOut) ++n.outside;
            }
        return n;
    };
    // Il raggio della sfera sullo schermo: asin(1/4) contro meta' del campo visivo (45 gradi).
    const QImage off = shot(QStringLiteral("object-volume-off.png"));
    const double half = off.height() * 0.5;
    const double rDisk = half * std::tan(std::asin(0.25)) / std::tan(22.5 * M_PI / 180.0);
    const QPointF centre(off.width() * 0.5, off.height() * 0.5);
    const QString green = QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0, 3.0, 0.0, 0.6); }");
    check(gl->objectVolumeHasInside(1) && !gl->objectVolumeShown(1),
          QStringLiteral("sfera di ray marching in una scena R3: ha un dentro, e il volume e' spento"));
    gl->setObjectVolumeCode(1, green);
    gl->setObjectVolumeEnabled(1, true);
    const QImage on = shot(QStringLiteral("object-volume-on.png"));
    const Changed c1 = changed(off, on, centre, 0.9 * rDisk, 1.1 * rDisk);
    check(gl->objectVolumeShown(1) && gl->objectVolumeError(1).isEmpty() && !gl->volumeShown()
              && c1.inside > 200 && c1.outside == 0,
          QStringLiteral("volume della sfera: cambiano i punti del suo disco (%1) e nessuno fuori (%2); il volume "
                         "della scena resta spento (%3)")
              .arg(c1.inside).arg(c1.outside).arg(gl->objectVolumeError(1)));

    // La sfera spostata a destra: il gas va con lei.
    gl->setObjectPosition(QVector3D(1.5f, 0.0f, 0.0f));
    const QImage movedOff = [&] {
        gl->setObjectVolumeEnabled(1, false);
        return shot(QStringLiteral("object-volume-moved-off.png"));
    }();
    gl->setObjectVolumeEnabled(1, true);
    const QImage movedOn = shot(QStringLiteral("object-volume-moved-on.png"));
    // Fuori asse la sfera si proietta come un'ellisse piu' larga: la sua
    // sagoma la da' l'immagine senza gas (la sfera trasparente sullo sfondo),
    // allargata di 8 pixel per il passo delle colonne del gas.
    Changed c2;
    {
        const QColor bg = movedOff.pixelColor(4, 4);
        const auto onSphere = [&](int x, int y) {
            for (int dy = -8; dy <= 8; dy += 4)
                for (int dx = -8; dx <= 8; dx += 4) {
                    const int xx = x + dx, yy = y + dy;
                    if (xx < 0 || yy < 0 || xx >= movedOff.width() || yy >= movedOff.height()) continue;
                    const QColor q = movedOff.pixelColor(xx, yy);
                    if (std::abs(q.red() - bg.red()) + std::abs(q.green() - bg.green()) + std::abs(q.blue() - bg.blue()) > 12)
                        return true;
                }
            return false;
        };
        for (int y = 0; y < movedOn.height(); y += 4)
            for (int x = 0; x < movedOn.width(); x += 4) {
                const QColor p = movedOff.pixelColor(x, y), q = movedOn.pixelColor(x, y);
                if (std::abs(p.red() - q.red()) + std::abs(p.green() - q.green()) + std::abs(p.blue() - q.blue()) < 30) continue;
                if (onSphere(x, y)) ++c2.inside;
                else ++c2.outside;
            }
    }
    check(c2.inside > 150 && c2.outside == 0,
          QStringLiteral("sfera spostata: il gas va con lei (%1 punti nella sua sagoma, %2 fuori)")
              .arg(c2.inside).arg(c2.outside));
    gl->setObjectPosition(QVector3D());

    // LE STELLE del volume dell'oggetto (2026-12-11): una in ogni cella di p,
    // niente gas. Si accendono punti solo nella sagoma della sfera.
    {
        gl->setObjectVolumeEnabled(1, false);
        const QImage starsOff = shot(QStringLiteral("object-volume-stars-off.png"));
        gl->setObjectVolumeCode(1, QStringLiteral(
            "vec4 volume(vec3 p) { return vec4(0.0); }\n"
            "float star(vec3 cell, out vec3 pos, out vec3 color) { pos = vec3(0.5); color = vec3(1.0); return 2.0; }\n"));
        gl->setObjectVolumeEnabled(1, true);
        const QImage starsOn = shot(QStringLiteral("object-volume-stars-on.png"));
        const Changed c = changed(starsOff, starsOn, centre, 0.95 * rDisk, 1.05 * rDisk);
        check(gl->objectVolumeShown(1) && c.inside > 50 && c.outside == 0,
              QStringLiteral("stelle del volume della sfera: punti accesi nella sua sagoma (%1), nessuno fuori (%2)")
                  .arg(c.inside).arg(c.outside));
        gl->setObjectVolumeCode(1, green);
    }

    // DA FUORI, OPACA (segnalato dall'utente, 2026-12-12): il gas e' dentro e la
    // superficie lo nasconde, quindi l'immagine e' quella senza volume. Prima
    // il gas stava nelle fette della griglia della scena, spesse mezza unita'
    // attorno all'oggetto, e quelle a cavallo della superficie le passavano
    // davanti: chiazze e anelli. Le stelle comprese, piu' d'una distanza e
    // direzione, l'ortogonale e l'oggetto ingrandito.
    {
        gl->setAlpha(1.0f);
        const QString gasAndStars = QStringLiteral(
            "vec4 volume(vec3 p) { return vec4(0.0, 3.0, 2.0, 0.6); }\n"
            "float star(vec3 cell, out vec3 pos, out vec3 color) { pos = vec3(0.5); color = vec3(1.0); return 2.0; }\n");
        gl->setObjectVolumeCode(1, gasAndStars);
        struct View {
            const char *name;
            QVector3D camera;
            float scale;
            int projection;
        };
        const int before = gl->projectionMode;
        for (const View &v : { View{ "vicino", QVector3D(0.0f, 0.0f, 1.5f), 1.0f, before },
                               View{ "a 4", QVector3D(0.0f, 0.0f, 4.0f), 1.0f, before },
                               View{ "di lato", QVector3D(0.7f, 0.5f, 2.6f), 1.0f, before },
                               View{ "grande 20", QVector3D(0.0f, 0.0f, 60.0f), 20.0f, before },
                               View{ "ortogonale", QVector3D(0.0f, 0.0f, 4.0f), 1.0f, int(GLWidget::Ortho4D) } }) {
            gl->setProjectionMode(v.projection);
            gl->setObjectScale(v.scale);
            gl->setCameraPos(v.camera);
            // In ortogonale il confronto e' con un volume VUOTO, non spento: un
            // volume acceso porta il piano vicino a quello della camera
            // (anyVolumeShown), l'origine dei raggi cambia di un arrotondamento
            // e qualche pixel radente del contorno (10 su 900000 a 3840x1780)
            // passa da superficie a fondo o viceversa, gas o non gas.
            const bool ortho = v.projection == int(GLWidget::Ortho4D);
            if (ortho) gl->setObjectVolumeCode(1, QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0); }\n"));
            gl->setObjectVolumeEnabled(1, ortho);
            const QImage a = shot(QStringLiteral("object-volume-opaque-off.png"));
            gl->setObjectVolumeCode(1, gasAndStars);
            gl->setObjectVolumeEnabled(1, true);
            const QImage b = shot(QStringLiteral("object-volume-opaque-%1.png").arg(QLatin1String(v.name)));
            int different = 0, worst = 0, covered = 0;
            const QColor bg = a.pixelColor(4, 4);
            for (int y = 0; y < a.height(); y += 2)
                for (int x = 0; x < a.width(); x += 2) {
                    const QColor p = a.pixelColor(x, y), q = b.pixelColor(x, y);
                    const int d = std::abs(p.red() - q.red()) + std::abs(p.green() - q.green()) + std::abs(p.blue() - q.blue());
                    if (p != bg) ++covered;
                    if (d > 6) ++different;
                    worst = std::max(worst, d);
                }
            check(gl->objectVolumeShown(1) && covered > 2000 && different == 0,
                  QStringLiteral("sfera opaca da fuori (%1): il gas dentro non si vede (%2 punti diversi su %3 della "
                                 "sfera, scarto massimo %4)")
                      .arg(QLatin1String(v.name)).arg(different).arg(covered).arg(worst));
        }
        gl->setProjectionMode(before);
        // Trasparente, grande 20 e a 60 dalla camera, oltre Reach (40): il gas
        // di un oggetto arriva dovunque arrivi l'oggetto. Prima spariva.
        gl->setAlpha(0.25f);
        gl->setObjectVolumeCode(1, green);
        gl->setObjectScale(20.0f);
        gl->setCameraPos(QVector3D(0.0f, 0.0f, 80.0f));
        gl->setObjectVolumeEnabled(1, false);
        const QImage farOff = shot(QStringLiteral("object-volume-far-off.png"));
        gl->setObjectVolumeEnabled(1, true);
        const QImage farOn = shot(QStringLiteral("object-volume-far-on.png"));
        const Changed c = changed(farOff, farOn, centre, 0.9 * rDisk, 1.05 * rDisk);
        check(c.inside > 200 && c.outside == 0,
              QStringLiteral("sfera trasparente oltre Reach: il suo gas si vede (%1 punti), e solo dentro di lei (%2 fuori)")
                  .arg(c.inside).arg(c.outside));
        gl->setObjectScale(1.0f);
        gl->setCameraPos(QVector3D(0.0f, 0.0f, 4.0f));
    }

    // LA PARETE VISTA DA DENTRO, TRASPARENTE E SENZA VOLUME (2026-12-12): la
    // camera vicino al centro, ogni raggio incontra la sfera e nessun pixel e'
    // dello sfondo. La ricerca delle facce (marchNextLayer) stimava la pendenza
    // col guscio del passo prima e in certe direzioni scavalcava la parete:
    // falci dello sfondo. Anche girata: le falci stanno lungo una diagonale
    // degli assi dell'oggetto.
    {
        gl->setObjectVolumeEnabled(1, false);
        gl->setAlpha(0.2f);
        const QQuaternion turned = gl->getRotationQuat();
        for (const float z : { 0.3f, 0.6f })
            for (const float angle : { -20.0f, 100.0f }) {
                gl->setCameraPos(QVector3D(0.0f, 0.0f, z));
                gl->setRotationQuat(QQuaternion::fromAxisAndAngle(1.0f, 0.3f, 0.0f, angle));
                const QImage img = shot(QStringLiteral("rm-transparent-inside-%1-%2.png").arg(int(z * 10)).arg(int(angle)));
                const QVector3D bgc = gl->m_bgColor;
                const QColor bg = QColor::fromRgbF(bgc.x(), bgc.y(), bgc.z());
                int holes = 0;
                for (int y = 0; y < img.height(); y += 2)
                    for (int x = 0; x < img.width(); x += 2) {
                        const QColor q = img.pixelColor(x, y);
                        if (std::abs(q.red() - bg.red()) + std::abs(q.green() - bg.green()) + std::abs(q.blue() - bg.blue()) < 6)
                            ++holes;
                    }
                check(holes == 0, QStringLiteral("sfera trasparente da dentro (camera a %1, girata di %2): la parete copre "
                                                 "tutta la vista (%3 punti di sfondo)").arg(z).arg(angle).arg(holes));
            }
        gl->setRotationQuat(turned);
    }

    // Da dentro, la sfera opaca: senza volume la parete, col volume il gas davanti.
    gl->setAlpha(1.0f);
    gl->setCameraPos(QVector3D(0.0f, 0.0f, 0.3f));
    gl->setObjectVolumeEnabled(1, false);
    const QImage insideOff = shot(QStringLiteral("object-volume-inside-off.png"));
    gl->setObjectVolumeEnabled(1, true);
    const QImage insideOn = shot(QStringLiteral("object-volume-inside-on.png"));
    const Changed c3 = changed(insideOff, insideOn, centre, 1e9, 1e9);
    const QColor mid = insideOn.pixelColor(insideOn.width() / 2, insideOn.height() / 2);
    const QColor midOff = insideOff.pixelColor(insideOff.width() / 2, insideOff.height() / 2);
    check(c3.inside > 1000 && mid.green() > midOff.green() + 30,
          QStringLiteral("da dentro la sfera opaca: il gas davanti alla parete (%1 punti cambiano, verde al centro "
                         "%2 -> %3)").arg(c3.inside).arg(midOff.green()).arg(mid.green()));

    // Col volume della scena acceso: fuori dal disco il suo gas, dentro quello
    // della sfera.
    gl->setCameraPos(QVector3D(0.0f, 0.0f, 4.0f));
    gl->setAlpha(0.25f);
    gl->setVolumeCode(QString());
    gl->setVolumeEnabled(true);
    gl->setObjectVolumeEnabled(1, false);
    const QImage envOnly = shot(QStringLiteral("object-volume-env-only.png"));
    gl->setObjectVolumeEnabled(1, true);
    const QImage both = shot(QStringLiteral("object-volume-env-and-object.png"));
    const Changed c4 = changed(envOnly, both, centre, 0.9 * rDisk, 1.1 * rDisk);
    const Changed c5 = changed(off, envOnly, centre, 0.0, 1.1 * rDisk);
    check(gl->volumeShown() && c4.inside > 200 && c4.outside == 0 && c5.outside > 200,
          QStringLiteral("col volume della scena: il suo gas fuori dal disco (%1 punti), quello della sfera "
                         "dentro (%2 punti) e non fuori (%3)")
              .arg(c5.outside).arg(c4.inside).arg(c4.outside));

    // IL GAS DELLA SCENA RESTA FUORI DA UN OGGETTO COL SUO VOLUME (chiesto
    // dall'utente, 2026-12-13): prima i due si mischiavano. Un gas e una stella
    // della scena che stanno SOLO dentro la sfera: senza il volume della sfera
    // si vedono, col suo l'immagine e' quella di una scena vuota. (Entro 0.5 dal
    // centro: in ortogonale una fetta del gas e' spessa 0.6.) Da fuori, da
    // dentro e in ortogonale.
    {
        const QString insideOnly = QStringLiteral(
            "vec4 volume(vec3 p) { return length(p) < 0.5 ? vec4(2.0, 0.0, 1.0, 1.5) : vec4(0.0); }\n"
            "float star(vec3 cell, out vec3 pos, out vec3 color) { pos = vec3(0.3); color = vec3(1.0);"
            " return cell == vec3(0.0) ? 3.0 : 0.0; }\n");
        const QString nothing = QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0); }\n");
        const auto different = [](const QImage &a, const QImage &b, int over) {
            int n = 0;
            for (int y = 0; y < a.height(); y += 2)
                for (int x = 0; x < a.width(); x += 2) {
                    const QColor p = a.pixelColor(x, y), q = b.pixelColor(x, y);
                    if (std::abs(p.red() - q.red()) + std::abs(p.green() - q.green()) + std::abs(p.blue() - q.blue()) > over) ++n;
                }
            return n;
        };
        const int projection = gl->projectionMode;
        struct View {
            const char *name;
            float z;
            int projection;
            float alpha;
        };
        gl->setObjectVolumeCode(1, green);
        for (const View &v : { View{ "da fuori", 4.0f, projection, 0.25f }, View{ "da dentro", 0.5f, projection, 0.25f },
                               View{ "da dentro, opaca", 0.5f, projection, 1.0f },
                               View{ "in ortogonale", 4.0f, int(GLWidget::Ortho4D), 0.25f } }) {
            gl->setProjectionMode(v.projection);
            gl->setCameraPos(QVector3D(0.0f, 0.0f, v.z));
            gl->setAlpha(v.alpha);
            const QString tag = QString::fromLatin1(v.name).replace(QLatin1Char(' '), QLatin1Char('-')).remove(QLatin1Char(','));
            gl->setObjectVolumeEnabled(1, true);
            gl->setVolumeCode(insideOnly);
            const QImage kept = shot(QStringLiteral("object-volume-apart-%1.png").arg(tag));
            gl->setVolumeCode(nothing);
            const QImage empty = shot(QStringLiteral("object-volume-apart-empty.png"));
            gl->setObjectVolumeEnabled(1, false);
            const QImage without = shot(QStringLiteral("object-volume-apart-none.png"));
            gl->setVolumeCode(insideOnly);
            const QImage mixed = shot(QStringLiteral("object-volume-apart-scene.png"));
            const int apart = different(kept, empty, 6), seen = different(mixed, without, 30);
            check(gl->volumeShown() && apart == 0 && seen > 500,
                  QStringLiteral("gas e stella della scena dentro la sfera, %1: col volume della sfera non ci entrano "
                                 "(%2 punti diversi dalla scena vuota), senza si' (%3 punti)")
                      .arg(QLatin1String(v.name)).arg(apart).arg(seen));
        }
        gl->setProjectionMode(projection);

        // VUOTO (Density a 0), in un gas della scena uniforme che solo splende:
        // la luce cala della corda della sfera, 2 sqrt(1 - d^2) (d la distanza
        // del raggio dal centro), e dietro la sfera il gas c'e' di nuovo.
        const float reach = gl->volumeReach();
        gl->setVolumeReach(10.0f);
        gl->setCameraPos(QVector3D(0.0f, 0.0f, 4.0f));
        gl->setAlpha(0.01f);
        gl->setVolumeCode(QStringLiteral("vec4 volume(vec3 p) { return vec4(0.06, 0.0, 0.0, 0.0); }\n"));
        const QImage filled = shot(QStringLiteral("object-volume-filled.png"));
        gl->setObjectVolumeDensity(1, 0.0f);
        gl->setObjectVolumeEnabled(1, true);
        const QImage hollow = shot(QStringLiteral("object-volume-hollow.png"));
        double worst = 0.0;
        QStringList got;
        for (const double at : { 0.0, 0.3, 0.6, 0.85 }) {
            const double angle = std::asin(at / 4.0);
            const int x = int(centre.x() + half * std::tan(angle) / std::tan(22.5 * M_PI / 180.0)), y = int(centre.y());
            const double want = 255.0 * 0.06 * 2.0 * std::sqrt(1.0 - at * at);
            const double lost = filled.pixelColor(x, y).red() - hollow.pixelColor(x, y).red();
            worst = std::max(worst, std::abs(lost - want));
            got << QStringLiteral("%1/%2").arg(lost, 0, 'f', 0).arg(want, 0, 'f', 1);
        }
        check(worst < 3.0 && filled.pixelColor(int(centre.x()), int(centre.y())).red() < 250,
              QStringLiteral("sfera vuota nel gas della scena: manca la luce della sua corda, %1").arg(got.join(QStringLiteral(", "))));
        gl->setObjectVolumeDensity(1, 1.0f);
        gl->setVolumeReach(reach);
        gl->setVolumeCode(QString());
    }
    gl->setVolumeEnabled(false);
    gl->setObjectVolumeEnabled(1, false);
    gl->setAlpha(1.0f);
}

// LO ZOOM DEL VOLUME COI GESTI (tasto 3D Texture del dock Script; chiesto
// dall'utente, 2026-12-13), sul volume acceso del selezionato, col dock Script
// sulla texture: rotella e pinch cambiano la Scale, non la vista ne' l'oggetto;
// spento o cambiato bersaglio, la rotella torna della vista.
void ScenarioTest::volumeZoomChecks()
{
    GLWidget *gl = m_mw->ui->glWidget;
    Ui::MainWindow *ui = m_mw->ui;
    const int k = gl->selectedObject();
    const QString who = k == 0 ? QStringLiteral("ambiente") : QStringLiteral("oggetto");
    const auto engineScale = [&] { return k == 0 ? gl->volumeScale() : gl->m_objects[size_t(k)]->volume.scale; };
    const auto wheel = [&](int delta) {
        const QPointF at(gl->width() / 2.0, gl->height() / 2.0);
        QWheelEvent e(at, gl->mapToGlobal(at), QPoint(), QPoint(0, delta), Qt::NoButton, Qt::NoModifier,
                      Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(gl, &e);
        wait(60);
    };
    const auto pinch = [&](double from, double to) {
        const QPointF c(gl->width() / 2.0, gl->height() / 2.0);
        const auto send = [&](QEvent::Type type, QEventPoint::State state, double half) {
            // Il punto medio si sposta anche: non deve trascinare niente.
            const QPointF drift(half, 0.3 * half);
            const QPointF a = c + drift - QPointF(half, 0.0), b = c + drift + QPointF(half, 0.0);
            QEventPoint pa(1, state, a, gl->mapToGlobal(a)), pb(2, state, b, gl->mapToGlobal(b));
            QMutableEventPoint::setPosition(pa, a);   // il costruttore non scrive position()
            QMutableEventPoint::setPosition(pb, b);
            QTouchEvent te(type, nullptr, Qt::NoModifier, { pa, pb });
            QCoreApplication::sendEvent(gl, &te);
        };
        send(QEvent::TouchBegin, QEventPoint::Pressed, from / 2.0);
        send(QEvent::TouchUpdate, QEventPoint::Updated, to / 2.0);
        send(QEvent::TouchEnd, QEventPoint::Released, to / 2.0);
        wait(60);
    };
    QPushButton *button = ui->btnFlatPreview;
    const float scale = m_mw->m_scene.volume.scale;
    check(button->isEnabled() && !button->isChecked() && button->text() == QLatin1String("3D Texture")
              && !gl->volumeZoomMode(),
          QStringLiteral("%1, bersaglio Volume: il tasto dice 3D Texture, acceso e non premuto (\"%2\")").arg(who, button->text()));
    const QMatrix4x4 view = gl->m_view;
    const QVector3D camera = gl->m_cameraPos;
    const float size = gl->objectScaleAt(k);
    const QVector3D place = gl->m_objects[size_t(k)]->position;
    button->click();
    wait(100);
    wheel(120);
    wheel(120);
    const float in = engineScale();
    const QString label = m_mw->m_volumeScaleLabel->text();
    wheel(-120);
    wheel(-120);
    const float back = engineScale();
    pinch(200.0, 300.0);
    const float pinched = engineScale();
    check(gl->volumeZoomMode() && !gl->isFlatView() && button->text() == (k == 0 ? QLatin1String("3D Scene") : QLatin1String("3D Shape"))
              && std::abs(in / scale - 1.3225f) < 1e-3f && std::abs(back / scale - 1.0f) < 1e-3f
              && std::abs(pinched / scale - 1.5f) < 0.02f && label == QString::number(double(in), 'f', 2)
              && std::abs(m_mw->m_scene.volume.scale - pinched) < 1e-6f,
          QStringLiteral("%1, 3D Texture premuto: due scatti di rotella Scale %2 -> %3, indietro %4, pinch da 200 a 300 "
                         "pixel %5; il dock la segue (%6)").arg(who).arg(scale).arg(in).arg(back).arg(pinched).arg(label));
    const bool still = qFuzzyCompare(gl->m_view, view) && gl->m_cameraPos == camera && gl->objectScaleAt(k) == size
                       && gl->m_objects[size_t(k)]->position == place;
    for (int i = 0; i < 40; ++i) gl->requestVolumeZoom(1.3f);
    const float top = engineScale();
    for (int i = 0; i < 40; ++i) gl->requestVolumeZoom(0.7f);
    const float bottom = engineScale();
    check(still && std::abs(top - 10.0f) < 1e-3f && std::abs(bottom - 0.1f) < 1e-4f,
          QStringLiteral("%1: camera e oggetto fermi, e la Scale resta fra %2 e %3").arg(who).arg(bottom).arg(top));
    m_mw->m_volumeScaleSlider->setValue(0);   // gia' li': lo riporta il motore
    gl->requestVolumeZoom(scale / engineScale());
    wait(60);
    // Un altro bersaglio lo spegne; di nuovo il Volume, la rotella e' della vista.
    QRadioButton *other = k == 0 ? ui->radioBackground : ui->radioSurface;
    other->click();
    wait(100);
    const bool off = !button->isChecked() && !gl->volumeZoomMode() && !gl->isFlatView()
                     && button->text().startsWith(QLatin1String("2D"));
    m_mw->m_radioVolume->click();
    wait(100);
    const float before = engineScale();
    wheel(120);
    const bool viewMoved = gl->m_cameraPos != camera || gl->objectScaleAt(k) != size;
    check(off && button->text() == QLatin1String("3D Texture") && !button->isChecked() && viewMoved
              && engineScale() == before && std::abs(before / scale - 1.0f) < 1e-3f,
          QStringLiteral("%1: cambiato bersaglio il tasto si spegne e torna 2D, e la rotella e' di nuovo della vista").arg(who));
    gl->setCameraPos(camera);
    if (k > 0) gl->setObjectScaleAt(k, size);
    wait(60);
}

// IL VOLUME DENTRO UNA SUPERFICIE PARAMETRICA (chiesto dall'utente, 2026-12-13):
// l'interno si legge dagli attraversamenti del raggio. Un gas uniforme che solo
// splende fa luce quanto la corda del raggio nell'interno: si misura quella, pixel
// per pixel, cosi' si vedono anche le righe di una cucitura.
void ScenarioTest::runMeshVolumeScenarios()
{
    using Inside = SurfaceObject::VolumeInside;
    GLWidget *gl = m_mw->ui->glWidget;
    Ui::MainWindow *ui = m_mw->ui;
    m_lines.append(QStringLiteral("-- il volume dentro una superficie parametrica --"));
    const QString base = QStringLiteral("surfaces/Parametric/");
    const QString glow = QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0, 0.03, 0.0, 0.0); }\n");   // per unita' di p: 0.3 dell'oggetto
    const auto still = [&] {
        gl->setNutationSpeed(0.0f);
        gl->setPrecessionSpeed(0.0f);
        gl->setSpinSpeed(0.0f);
        if (gl->isObjectRotating(1)) m_mw->onStopClicked();
        gl->setObjectPosition(QVector3D());
        gl->setObjectScale(1.0f);
        gl->setCameraYaw(0.0f);
        gl->setCameraPitch(0.0f);
        gl->setCameraRoll(0.0f);
    };
    // La risposta della sonda del bordo: aspetta che la geometria si fermi.
    const auto inside = [&] {
        for (int i = 0; i < 40 && gl->volumeInsideState(*gl->m_objects[1]) == Inside::Unknown; ++i) wait(100);
        wait(100);
        return int(gl->volumeInsideState(*gl->m_objects[1]));
    };
    const auto grab = [&](const QString &file) {
        wait(250);
        const QImage img = gl->grabFramebuffer();
        if (!file.isEmpty()) img.save(m_outDir + QLatin1Char('/') + file);
        return img;
    };
    // La luce del gas (verde, 0..255) in ogni punto: con lui meno con un volume
    // vuoto (non spento: in ortogonale un volume acceso sposta il piano vicino).
    const auto light = [&](const QString &file) {
        const QString code = gl->m_objects[1]->volume.code;
        gl->setObjectVolumeCode(1, QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0); }\n"));
        gl->setObjectVolumeEnabled(1, true);
        const QImage off = grab(QString());
        gl->setObjectVolumeCode(1, code);
        const QImage on = grab(file);
        QVector<int> v(off.width() * off.height());
        for (int y = 0; y < off.height(); ++y)
            for (int x = 0; x < off.width(); ++x)
                v[y * off.width() + x] = qGreen(on.pixel(x, y)) - qGreen(off.pixel(x, y));
        return std::make_pair(off.size(), v);
    };

    // LA SFERA di raggio 1: la corda a ogni distanza dal centro, da tre direzioni
    // (la cucitura e i poli davanti, di lato, di sbieco). I limiti del file sono
    // troncati (6.28318): la cucitura ha davvero una fessura.
    if (!buildScene(false, { base + QStringLiteral("Surfaces/Equations/R3/Sphere.json") })) return;
    m_mw->selectSceneObjectFromUi(1);
    still();
    check(inside() == Inside::Closed && m_mw->m_radioVolume->isVisibleTo(ui->panelBackgroundTarget),
          QStringLiteral("sfera parametrica: chiusa, col radio Volume"));
    gl->setObjectVolumeCode(1, glow);
    gl->setAlpha(0.02f);
    const double tanHalf = std::tan(22.5 * M_PI / 180.0);
    struct Pose {
        const char *name;
        QVector3D axis;
        float angle;
        float z;
    };
    for (const Pose &p : { Pose{ "com'e'", QVector3D(1.0f, 0.0f, 0.0f), 0.0f, 4.0f },
                           Pose{ "di lato", QVector3D(1.0f, 0.0f, 0.0f), 90.0f, 4.0f },
                           Pose{ "di sbieco", QVector3D(1.0f, 0.7f, 0.2f), 50.0f, 4.0f },
                           Pose{ "da dentro", QVector3D(1.0f, 0.7f, 0.2f), 50.0f, 0.4f } }) {
        gl->setRotationQuat(QQuaternion::fromAxisAndAngle(p.axis, p.angle));
        gl->setCameraPos(QVector3D(0.0f, 0.0f, p.z));
        const auto l = light(QStringLiteral("mesh-volume-sphere-%1.png").arg(int(p.angle + p.z * 1000)));
        const int w = l.first.width(), h = l.first.height();
        int wrong = 0, outside = 0, covered = 0;
        double worst = 0.0;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const double tx = (x + 0.5 - 0.5 * w) / (0.5 * h) * tanHalf, ty = (y + 0.5 - 0.5 * h) / (0.5 * h) * tanHalf;
                const double n = std::sqrt(1.0 + tx * tx + ty * ty);
                // La distanza del raggio dal centro, e il piede della perpendicolare.
                const double along = p.z / n, d2 = double(p.z) * p.z - along * along;
                double chord = d2 < 1.0 ? 2.0 * std::sqrt(1.0 - d2) : 0.0;
                if (p.z < 1.0f) chord = along + std::sqrt(std::max(0.0, 1.0 - d2));
                // Il poligono sta dentro la sfera: sull'orlo la corda vera cala.
                if (chord > 0.0 && chord < 0.5) continue;
                // Le pareti, appena visibili, ne tolgono un cinquantesimo ciascuna.
                const double walls = p.z < 1.0f ? 0.98 : 0.98 * 0.98;
                const double got = l.second[y * w + x], want = 255.0 * 0.3 * chord * walls;
                if (chord == 0.0) { if (got > 3) ++outside; continue; }
                ++covered;
                worst = std::max(worst, std::abs(got - want));
                if (std::abs(got - want) > 4.0) ++wrong;
            }
        check(covered > 10000 && wrong == 0 && outside == 0,
              QStringLiteral("sfera parametrica %1: la luce del gas e' quella della corda (%2 punti, %3 sbagliati, scarto "
                             "massimo %4; fuori %5)")
                  .arg(QLatin1String(p.name)).arg(covered).arg(wrong).arg(worst, 0, 'f', 1).arg(outside));
    }

    // OPACA, DA FUORI: il gas non si vede, da vicino, da lontano e in ortogonale.
    gl->setAlpha(1.0f);
    gl->setObjectVolumeCode(1, QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0, 3.0, 2.0, 0.6); }\n"
        "float star(vec3 cell, out vec3 pos, out vec3 color) { pos = vec3(0.5); color = vec3(1.0); return 2.0; }\n"));
    const int projection = gl->projectionMode;
    for (const auto &[name, z, scale, mode] : { std::make_tuple("vicino", 1.5f, 1.0f, projection),
                                                std::make_tuple("a 4", 4.0f, 1.0f, projection),
                                                std::make_tuple("grande 20, a 60", 60.0f, 20.0f, projection),
                                                std::make_tuple("ortogonale", 4.0f, 1.0f, int(GLWidget::Ortho4D)) }) {
        gl->setProjectionMode(mode);
        gl->setObjectScale(scale);
        gl->setCameraPos(QVector3D(0.0f, 0.0f, z));
        const auto l = light(QString());
        int different = 0, worst = 0;
        for (int v : l.second) {
            if (std::abs(v) > 4) ++different;
            worst = std::max(worst, std::abs(v));
        }
        check(different == 0, QStringLiteral("sfera parametrica opaca da fuori (%1): il gas dentro non si vede (%2 punti "
                                             "diversi, scarto massimo %3)").arg(QLatin1String(name)).arg(different).arg(worst));
    }
    gl->setProjectionMode(projection);
    still();

    // Da dentro, opaca: il gas davanti alla parete. E a fil di ferro, da fuori.
    const auto lit = [](const std::pair<QSize, QVector<int>> &l) {
        int n = 0;
        for (int v : l.second) if (v > 30) ++n;
        return n;
    };
    gl->setCameraPos(QVector3D(0.0f, 0.0f, 0.3f));
    const int within = lit(light(QStringLiteral("mesh-volume-inside.png")));
    gl->setCameraPos(QVector3D(0.0f, 0.0f, 4.0f));
    ui->radioSurface->click();
    ui->radioWF->click();
    const int wires = lit(light(QStringLiteral("mesh-volume-wire.png")));
    ui->radioPhong->click();
    check(within > 100000 && wires > 20000,
          QStringLiteral("sfera parametrica: il gas si vede da dentro l'opaca (%1 punti) e nel fil di ferro (%2)")
              .arg(within).arg(wires));

    // IL GAS DELLA SCENA resta fuori, come dal ray marching.
    gl->setAlpha(0.25f);
    gl->setObjectVolumeCode(1, QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0, 3.0, 0.0, 0.6); }\n"));
    gl->setObjectVolumeEnabled(1, true);
    gl->setVolumeScale(1.0f);
    gl->setVolumeCode(QStringLiteral("vec4 volume(vec3 p) { return length(p) < 0.5 ? vec4(2.0, 0.0, 1.0, 1.5) : vec4(0.0); }\n"));
    gl->setVolumeEnabled(true);
    const QImage kept = grab(QStringLiteral("mesh-volume-apart.png"));
    gl->setVolumeCode(QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0); }\n"));
    const QImage empty = grab(QString());
    gl->setVolumeEnabled(false);
    int mixed = 0;
    for (int y = 0; y < kept.height(); y += 2)
        for (int x = 0; x < kept.width(); x += 2)
            if (std::abs(qRed(kept.pixel(x, y)) - qRed(empty.pixel(x, y))) > 3) ++mixed;
    check(mixed == 0, QStringLiteral("gas della scena dentro la sfera parametrica: non ci entra (%1 punti diversi)").arg(mixed));

    // NEL PANORAMA e in una CATTURA a 6000 pixel, ben oltre la vista: il gas c'e'.
    gl->setProjectionMode(GLWidget::PerspectiveWide4D);
    const bool panorama = gl->panoramaView();
    const int around = lit(light(QStringLiteral("mesh-volume-panorama.png")));
    // Da dentro: il gas e' in ogni direzione, anche sulla cucitura dietro la camera
    // (i bordi sinistro e destro), dove i triangoli li disegnano le altre due copie.
    {
        const QVector3D camera = gl->getCameraPos();
        gl->setCameraPos(QVector3D(0.0f, 0.0f, 0.4f));
        const auto l = light(QStringLiteral("mesh-volume-panorama-inside.png"));
        gl->setCameraPos(camera);
        const int w = l.first.width(), h = l.first.height();
        int dark = 0, seen = 0;
        for (int y = h / 3; y < 2 * h / 3; ++y)
            for (int x = 0; x < w; ++x) { ++seen; if (l.second[y * w + x] < 10) ++dark; }
        check(dark == 0, QStringLiteral("sfera parametrica, Panorama da dentro: il gas in ogni direzione (%1 punti senza su %2)")
                             .arg(dark).arg(seen));
    }
    gl->setProjectionMode(projection);
    const auto green = [&](bool on) {
        gl->setObjectVolumeEnabled(1, on);
        gl->beginHiResCapture(6000, 3376);
        const QImage img = gl->getFrameForVideo(6000, 3376, true);
        gl->endHiResCapture();
        wait(200);
        return img.isNull() ? -1 : qGreen(img.pixel(img.width() / 2, img.height() / 2));
    };
    const int gasOff = green(false), gasOn = green(true);
    check(panorama && around > 3000 && gasOff >= 0 && gasOn > gasOff + 30,
          QStringLiteral("sfera parametrica: il gas nel Panorama (%1 punti) e in una cattura a 6000x3376 (verde al centro "
                         "%2 -> %3)").arg(around).arg(gasOff).arg(gasOn));

    // DALLA LIBRARY, salvata e riaperta.
    {
        const QVector<LibraryItem> &all = m_mw->m_libraryManager.m_textures;
        int volume = -1;
        for (int i = 0; i < all.size(); ++i) if (all[i].isVolume && all[i].name == QLatin1String("Nebula")) volume = i;
        if (volume >= 0) m_mw->handleTextureSelection(volume);
        wait(400);
        const QString code = m_mw->m_scene.volume.code;
        const bool applied = m_mw->editingVolume() && gl->objectVolumeShown(1) && gl->objectVolumeError(1).isEmpty()
                             && !code.isEmpty() && gl->m_objects[1]->volume.code == code;
        PresetSerializer::MotionRunState run;
        const QJsonObject scene = m_mw->m_presetSerializer->buildSceneJson(QStringLiteral("Mesh Volume"), run, false);
        const QString path = m_outDir + QStringLiteral("/mesh-volume.json");
        QFile f(path);
        if (f.open(QIODevice::WriteOnly)) f.write(QJsonDocument(scene).toJson());
        f.close();
        m_discardOnPrompt = true;
        const bool loaded = m_mw->loadSceneFile(path);
        m_discardOnPrompt = false;
        wait(1500);
        check(applied && loaded && gl->objectVolumeShown(1) && gl->m_objects[1]->volume.code == code
                  && !m_mw->hasUnsavedWork(),
              QStringLiteral("Nebula dalla Library nella sfera parametrica (%1), salvata e riaperta: c'e' (%2)")
                  .arg(applied).arg(gl->objectVolumeShown(1)));
    }

    // IL TORO: di taglio due tratti, e nel buco niente.
    if (!buildScene(false, { base + QStringLiteral("Surfaces/Equations/R3/Torus.json") })) return;
    m_mw->selectSceneObjectFromUi(1);
    still();
    const int torus = inside();
    gl->setAlpha(0.02f);
    gl->setObjectVolumeCode(1, glow);
    QStringList got;
    bool through = true;
    for (const float angle : { 0.0f, 90.0f }) {
        gl->setRotationQuat(QQuaternion::fromAxisAndAngle(1.0f, 0.0f, 0.0f, angle));
        gl->setCameraPos(QVector3D(0.0f, 0.0f, 12.0f));
        const auto l = light(QStringLiteral("mesh-volume-torus-%1.png").arg(int(angle)));
        const int mid = l.second[(l.first.height() / 2) * l.first.width() + l.first.width() / 2];
        got << QStringLiteral("%1 gradi: centro %2, accesi %3").arg(angle).arg(mid).arg(lit(l));
        through = through && (angle == 0.0f || mid > 20 || mid <= 3);
    }
    check(torus == Inside::Closed && through, QStringLiteral("toro parametrico: %1").arg(got.join(QStringLiteral("; "))));

    // APERTE: niente radio, e una texture Volumes si rifiuta. Col Volume, il dock
    // lascia il bersaglio.
    int nebula = -1;
    const QVector<LibraryItem> &tex = m_mw->m_libraryManager.m_textures;
    for (int i = 0; i < tex.size(); ++i) if (tex[i].isVolume && tex[i].name == QLatin1String("Nebula")) nebula = i;
    struct Case {
        const char *file;
        int state;
    };
    for (const Case &c : { Case{ "Surfaces/Equations/R3/Enneper.json", Inside::Open },
                           Case{ "Surfaces/Equations/R3/Oloid.json", Inside::Closed },
                           Case{ "Surfaces/Equations/Non-orientables/Klein Bottle 3D.json", Inside::Closed },
                           Case{ "Surfaces/Tubes/Trefoil Tube.json", Inside::Closed },
                           Case{ "Solid Curves/Single Curves/Open Helix.json", Inside::Open },
                           Case{ "Solid Curves/Single Curves/Trefoil Knot.json", Inside::Closed },
                           Case{ "Surfaces/Multi Meshes/R3/Nested Tori.json", Inside::Closed } }) {
        if (!buildScene(false, { base + QLatin1String(c.file) })) continue;
        m_mw->selectSceneObjectFromUi(0);
        wait(100);
        m_mw->m_radioVolume->click();
        m_mw->selectSceneObjectFromUi(1);
        const int state = inside();
        wait(200);
        const bool radio = m_mw->m_radioVolume->isVisibleTo(ui->panelBackgroundTarget);
        m_lastPopup.clear();
        if (c.state == Inside::Open && nebula >= 0) m_mw->handleTextureSelection(nebula);
        wait(200);
        const bool refused = m_lastPopup.contains(QLatin1String("This surface is open"));
        check(state == c.state && radio == (state != Inside::Open) && m_mw->editingVolume() == radio
                  && refused == (c.state == Inside::Open),
              QStringLiteral("%1: %2 (1 chiusa, 3 aperta), radio Volume %3, texture Volumes rifiutata %4")
                  .arg(QLatin1String(c.file)).arg(state).arg(radio).arg(refused));
    }
}

// DUE OGGETTI VUOTI (Density a 0) in un gas della scena uniforme che solo
// splende: al centro manca la luce dei tratti dentro l'uno o l'altro, contata una
// volta sola. La piccola dentro la grande: quanto la grande; dietro: la somma;
// infilata a meta': l'unione.
void ScenarioTest::runObjectVolumePairScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    const QString sphere = QStringLiteral("surfaces/Implicit/3D/Sphere.json");
    if (!buildScene(false, { sphere, sphere })) return;
    const bool rotating = gl->isObjectRotating(1) || gl->isObjectRotating(2);
    if (rotating) m_mw->onStopClicked();
    // La luce della scena Side, quella con cui le sfere in ray marching erano
    // sempre illuminate: la superficie (alpha 0.01) aggiunge un filo di luce, e
    // la misura e' quella del gas (con la Front, piu' chiara al centro, il
    // conto usciva di qualche decimo dalla tolleranza). Prima delle selezioni:
    // la posizione, piu' sotto, va alla sfera 2 selezionata.
    m_mw->selectSceneObject(0);
    m_mw->ui->comboLightStyle->setCurrentIndex(1);
    for (int k = 1; k <= 2; ++k) {
        m_mw->selectSceneObject(k);
        gl->setObjectScale(k == 1 ? 1.0f : 0.5f);
        gl->setObjectPosition(QVector3D());
        gl->setAlpha(0.01f);
        m_mw->m_volumeDensitySlider->setValue(0);
        check(gl->m_objects[size_t(k)]->volume.density == 0.0f && m_mw->m_scene.volume.density == 0.0f
                  && m_mw->m_volumeDensityLabel->text() == QLatin1String("0.00"),
              QStringLiteral("sfera %1: Density all'estremo sinistro e' zero").arg(k));
    }
    // Dopo le selezioni, che rimettono nel motore i cursori della scena.
    const float reach = gl->volumeReach();
    gl->setVolumeReach(10.0f);
    gl->setVolumeCode(QStringLiteral("vec4 volume(vec3 p) { return vec4(0.06, 0.0, 0.0, 0.0); }\n"));
    gl->setCameraPos(QVector3D(0.0f, 0.0f, 4.0f));
    gl->setCameraYaw(0.0f);
    gl->setCameraPitch(0.0f);
    gl->setCameraRoll(0.0f);
    gl->setVolumeEnabled(true);
    const auto red = [&](bool hollow, const QString &file) {
        gl->setObjectVolumeEnabled(1, hollow);
        gl->setObjectVolumeEnabled(2, hollow);
        wait(300);
        const QImage img = gl->grabFramebuffer();
        img.save(m_outDir + QLatin1Char('/') + file);
        return img.pixelColor(img.width() / 2, img.height() / 2).red();
    };
    struct Pair {
        const char *name;
        float z;
        double inside;
    };
    for (const Pair &c : { Pair{ "una dentro l'altra", 0.0f, 2.0 }, Pair{ "una dietro l'altra", -2.5f, 3.0 },
                           Pair{ "infilate", -1.0f, 2.5 } }) {
        gl->setObjectPosition(QVector3D(0.0f, 0.0f, c.z));
        const int lost = red(false, QStringLiteral("object-volume-pair-off.png"))
                         - red(true, QStringLiteral("object-volume-pair%1.png").arg(int(-10 * c.z)));
        const double want = 255.0 * 0.06 * c.inside;
        check(gl->objectVolumeShown(1) && gl->objectVolumeShown(2) && std::abs(lost - want) < 3.5,
              QStringLiteral("due sfere vuote, %1: manca la luce di %2 unita' (%3, attesa %4)")
                  .arg(QLatin1String(c.name)).arg(c.inside).arg(lost).arg(want, 0, 'f', 1));
    }
    gl->setVolumeEnabled(false);
    gl->setVolumeReach(reach);
    gl->setVolumeCode(QString());
}

// SUPERFICI APERTE E CHIUSE (segnalato dall'utente, 2026-12-12): il gas riempie
// solo una superficie chiusa. Aperta: senza fine (gyroid, tubo), o a guscio e
// tagliata dal cubo; nel pieno il taglio ha il coperchio, e chiude. Con un meno
// davanti all'equazione (Chain) l'interno e' la parte positiva.
void ScenarioTest::runObjectVolumeOpenScenarios()
{
    using Inside = SurfaceObject::VolumeInside;
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    m_lines.append(QStringLiteral("-- il volume dentro un oggetto: superfici aperte e chiuse --"));
    const auto shot = [&](const QString &file) {
        wait(250);
        const QImage img = gl->grabFramebuffer();
        img.save(m_outDir + QLatin1Char('/') + file);
        return img;
    };
    // I punti che cambiano, sulla superficie e sullo sfondo della prima immagine.
    const auto changes = [](const QImage &off, const QImage &on, int *onSurface, int *onBackground) {
        *onSurface = *onBackground = 0;
        const QColor bg = off.pixelColor(4, 4);
        for (int y = 0; y < off.height(); y += 3)
            for (int x = 0; x < off.width(); x += 3) {
                const QColor p = off.pixelColor(x, y), q = on.pixelColor(x, y);
                if (std::abs(p.red() - q.red()) + std::abs(p.green() - q.green()) + std::abs(p.blue() - q.blue()) < 12) continue;
                ++(p == bg ? *onBackground : *onSurface);
            }
    };
    const auto still = [&] {
        gl->setObjectPosition(QVector3D());
        gl->setNutationSpeed(0.0f);
        gl->setPrecessionSpeed(0.0f);
        gl->setSpinSpeed(0.0f);
        if (gl->isObjectRotating(1)) m_mw->onStopClicked();
    };
    const QString gas = QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0, 0.6, 0.0, 0.3); }\n");

    // IL GIUDIZIO, su superfici della Library e su equazioni scritte qui.
    struct Case { const char *file; int shell; int solid; };
    for (const Case &c : { Case{ "Torus", Inside::Closed, Inside::Closed },
                           Case{ "Gyroid", Inside::Open, Inside::Closed },
                           Case{ "Monkey Saddle", Inside::Open, Inside::Closed },
                           Case{ "Chain", Inside::ClosedInverted, Inside::Open } }) {
        if (!buildScene(false, { QStringLiteral("surfaces/Implicit/3D/%1.json").arg(QLatin1String(c.file)) })) return;
        m_mw->selectSceneObjectFromUi(1);
        still();
        m_mw->applyImplicitShellMode(true);
        const int shell = volumeInsideOf(1);
        const bool shellRadio = m_mw->m_radioVolume->isVisibleTo(ui->panelBackgroundTarget);
        m_mw->applyImplicitShellMode(false);
        const int solid = volumeInsideOf(1);
        const bool solidRadio = m_mw->m_radioVolume->isVisibleTo(ui->panelBackgroundTarget);
        check(shell == c.shell && solid == c.solid && shellRadio == (c.shell != Inside::Open)
                  && solidRadio == (c.solid != Inside::Open),
              QStringLiteral("%1: a guscio %2, piena %3 (1 chiusa, 2 chiusa col segno rovesciato, 3 aperta); il radio "
                             "Volume c'e' quando e' chiusa (%4 %5)")
                  .arg(QLatin1String(c.file)).arg(shell).arg(solid).arg(shellRadio).arg(solidRadio));
    }

    // IL SEGNO ROVESCIATO, trasparente: il gas sta nella superficie, non attorno.
    if (!buildScene(false, { QStringLiteral("surfaces/Implicit/3D/Filament Cube.json") })) return;
    m_mw->selectSceneObjectFromUi(1);
    still();
    m_mw->applyImplicitShellMode(true);
    gl->setAlpha(0.3f);
    gl->setObjectScale(1.0f);
    gl->setRotationQuat(QQuaternion::fromAxisAndAngle(1.0f, 0.4f, 0.0f, 35.0f));
    gl->setCameraPos(QVector3D(0.0f, 0.0f, 4.5f));
    gl->setCameraYaw(0.0f);
    gl->setCameraPitch(0.0f);
    gl->setCameraRoll(0.0f);
    const int cube = volumeInsideOf(1);
    gl->setObjectVolumeCode(1, gas);
    gl->setObjectVolumeEnabled(1, false);
    const QImage cubeOff = shot(QStringLiteral("object-volume-inverted-off.png"));
    gl->setObjectVolumeEnabled(1, true);
    const QImage cubeOn = shot(QStringLiteral("object-volume-inverted-on.png"));
    int surface = 0, background = 0;
    changes(cubeOff, cubeOn, &surface, &background);
    check(cube == Inside::ClosedInverted && surface > 500 && background == 0,
          QStringLiteral("Filament Cube, un meno davanti all'equazione: il gas nei suoi fili (%1 punti), niente sullo "
                         "sfondo (%2)").arg(surface).arg(background));

    // EQUAZIONI: un tubo sottile senza fine (fra un nodo e l'altro della sonda,
    // lontano), una sfera grande, un toro ai bordi della portata.
    if (!buildScene(false, { QStringLiteral("surfaces/Implicit/3D/Sphere.json") })) return;
    m_mw->selectSceneObjectFromUi(1);
    still();
    m_mw->applyImplicitShellMode(true);
    struct Field { const char *eq; int want; };
    for (const Field &f : { Field{ "x*x + y*y - 0.0025", Inside::Open },
                            Field{ "-(x*x + z*z - 0.0025)", Inside::Open },
                            Field{ "(x - y)*(x - y) + z*z - 0.01", Inside::Open },
                            Field{ "x*x + y*y - z", Inside::Open },
                            Field{ "x*x + y*y + z*z - 900.0", Inside::Closed },
                            Field{ "0.0001*(x*x + y*y + z*z - 0.0025)", Inside::Closed },
                            Field{ "1.0 - x*x - y*y - z*z", Inside::ClosedInverted } }) {
        gl->setImplicitEquation(QLatin1String(f.eq));
        const int got = volumeInsideOf(1);
        check(got == f.want && !gl->objectAt(1)->volumeInside->failed,
              QStringLiteral("%1 = 0: %2 (atteso %3)").arg(QLatin1String(f.eq)).arg(got).arg(f.want));
    }

    // APERTA COL VOLUME GIA' ACCESO: l'immagine e' quella senza volume.
    gl->setImplicitEquation(QStringLiteral("x*x + y*y - 0.25"));
    volumeInsideOf(1);
    gl->setAlpha(0.3f);
    gl->setCameraPos(QVector3D(0.0f, 0.0f, 4.0f));
    gl->setCameraYaw(0.0f);
    gl->setCameraPitch(0.0f);
    gl->setRotationQuat(QQuaternion::fromAxisAndAngle(1.0f, 0.0f, 0.0f, 60.0f));
    gl->setObjectVolumeCode(1, gas);
    gl->setObjectVolumeEnabled(1, false);
    const QImage tubeOff = shot(QStringLiteral("object-volume-open-off.png"));
    gl->setObjectVolumeEnabled(1, true);
    const QImage tubeOn = shot(QStringLiteral("object-volume-open-on.png"));
    changes(tubeOff, tubeOn, &surface, &background);
    check(surface == 0 && background == 0 && !gl->objectVolumeShown(1),
          QStringLiteral("cilindro senza fine col volume acceso: nessun gas (%1 punti cambiati)").arg(surface + background));

    // UNA TEXTURE VOLUMES della Library su una superficie aperta: rifiutata, e
    // l'avviso dice perche'.
    QString nebulaFile;
    for (const LibraryItem &it : m_mw->m_libraryManager.m_textures)
        if (it.isVolume && it.name == QLatin1String("Nebula")) nebulaFile = it.filePath;
    if (!nebulaFile.isEmpty()) {
        gl->setObjectVolumeEnabled(1, false);
        m_lastPopup.clear();
        selectTexture(QDir::fromNativeSeparators(nebulaFile).section(QLatin1Char('/'), -3));
        wait(300);
        check(m_lastPopup.contains(QLatin1String("This surface is open")) && !m_mw->editingVolume()
                  && !gl->m_objects[1]->volume.enabled,
              QStringLiteral("Nebula dalla Library su una superficie aperta: rifiutata, e l'avviso lo dice (%1)")
                  .arg(m_lastPopup.simplified()));
    }

    // CHE SI APRE E SI CHIUDE COL TEMPO: il radio resta, il gas segue. A tempi
    // dati, non a quelli dell'orologio: cos(3t) vale 0.83, -0.90, 0.96, -0.91.
    gl->setImplicitEquation(QStringLiteral("x*x + y*y + cos(3.0*t)*z*z - 1.0"));
    gl->setSurfaceAnimating(false);
    QStringList states;
    bool right = true, radioStays = true;
    for (const auto &[time, want] : { std::pair{ 0.2f, Inside::Closed }, std::pair{ 0.9f, Inside::Open },
                                      std::pair{ 2.0f, Inside::Closed }, std::pair{ 3.0f, Inside::Open } }) {
        gl->objectAt(1)->timeGeom = time;
        gl->update();
        const int state = volumeInsideOf(1);
        right = right && state == want;
        radioStays = radioStays && m_mw->m_radioVolume->isVisibleTo(ui->panelBackgroundTarget);
        states << QString::number(state);
    }
    check(right && radioStays,
          QStringLiteral("sfera che diventa iperboloide: si chiude e si apre col tempo (%1), il radio Volume resta (%2)")
              .arg(states.join(QLatin1Char(' '))).arg(radioStays));
}

// La risposta della sonda sull'oggetto (SurfaceObject::VolumeInside::State),
// quando non ce n'e' una in arrivo.
int ScenarioTest::volumeInsideOf(int index)
{
    GLWidget *gl = m_mw->ui->glWidget;
    for (int k = 0; k < 40; ++k) {
        wait(50);
        const SurfaceObject *o = gl->objectAt(index);
        if (k > 2 && o && o->volumeInside && !o->volumeInside->reading) break;
    }
    const SurfaceObject *o = gl->objectAt(index);
    return o && o->volumeInside ? int(o->volumeInside->state) : 0;
}

// LA STESSA COSA per le superfici PARAMETRICHE, tubi e multi-mesh compresi: il
// giudizio, e quanto tornano gli attraversamenti. Con un gas uniforme la luce
// varia piano: un pixel lontano da quella di tutti i suoi vicini e' una riga
// di una cucitura. Le immagini in mesh-*.png.
// spherical: in S3, ingrandita e da dentro, con le pareti a pixel (readCrossingsPeak).
void ScenarioTest::runMeshVolumeAudit(bool spherical)
{
    using Inside = SurfaceObject::VolumeInside;
    static const char *kState[4] = { "non si sa", "chiusa", "?", "APERTA" };
    QDirIterator it(m_root + QStringLiteral("/surfaces/Parametric"), { QStringLiteral("*.json") }, QDir::Files,
                    QDirIterator::Subdirectories);
    QStringList files;
    while (it.hasNext()) files << QDir(m_root).relativeFilePath(it.next());
    files.sort();
    GLWidget *gl = m_mw->ui->glWidget;
    for (const QString &rel : std::as_const(files)) {
        m_lastPopup.clear();
        pressNew();
        m_discardOnPrompt = true;
        m_mw->startScene(MainWindow::SceneSpace::Space3D);
        wait(200);
        m_discardOnPrompt = false;
        m_mw->addShapeToScene(shapePath(rel));
        wait(500);
        const QString name = rel.mid(20);
        if (gl->objectCount() != 2) { m_lines.append(QStringLiteral("GIUDIZIO %1 | non entra in una scena R3").arg(name, -60)); continue; }
        m_mw->selectSceneObjectFromUi(1);
        const bool animated = m_mw->masterActivity().anyRunning();
        m_mw->performMasterStop();
        for (int i = 0; i < 40 && gl->volumeInsideState(*gl->m_objects[1]) == Inside::Unknown; ++i) wait(100);
        const int state = gl->volumeInsideState(*gl->m_objects[1]);
        QString seams;
        if (state == Inside::Open && spherical) continue;
        if (spherical) {
            m_mw->switchSceneSpace(MainWindow::SceneSpace::SpaceS3);
            wait(300);
            gl->setSceneLattice(false);
            gl->setSphericalFogDensity(0.0);
            gl->setObjectPosition(QVector3D());
            gl->setObjectScale(3.0f * gl->m_objects[1]->scale);
            gl->setCurvedCameraLookAt(QVector3D(1.0f, 0.4f, 0.3f), QVector3D(0.0f, 0.0f, -2.0f), QVector3D(0.0f, 1.0f, 0.0f), 0.0f);
        }
        if (state != Inside::Open) {
            gl->setAlpha(0.02f);
            gl->setObjectVolumeCode(1, QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0, 0.05, 0.0, 0.0); }\n"));
            wait(300);
            const QImage off = gl->grabFramebuffer();
            gl->setObjectVolumeEnabled(1, true);
            wait(300);
            const QImage on = gl->grabFramebuffer();
            const int w = off.width(), h = off.height();
            const auto at = [&](int x, int y) { return qGreen(on.pixel(x, y)) - qGreen(off.pixel(x, y)); };
            int lit = 0, odd = 0;
            for (int y = 1; y < h - 1; ++y)
                for (int x = 1; x < w - 1; ++x) {
                    const int v = at(x, y);
                    if (v > 2) ++lit;
                    int lo = 1000, hi = -1000;
                    for (int j = -1; j <= 1; ++j)
                        for (int i = -1; i <= 1; ++i) {
                            if (!i && !j) continue;
                            const int q = at(x + i, y + j);
                            lo = std::min(lo, q);
                            hi = std::max(hi, q);
                        }
                    if (v < lo - 6 || v > hi + 6) ++odd;
                }
            seams = QStringLiteral(" | accesi %1 | fuori posto %2 (%3 per mille)").arg(lit, 7).arg(odd, 6)
                        .arg(lit ? 1000.0 * odd / lit : 0.0, 0, 'f', 2);
            on.scaledToWidth(640, Qt::SmoothTransformation)
                .save(m_outDir + QStringLiteral("/mesh-") + QFileInfo(rel).completeBaseName() + QStringLiteral(".png"));
            if (const auto p = gl->m_objects[1]->volumePairs)
                seams += QStringLiteral(" | coppie %1%2").arg(p->share, 0, 'f', 2).arg(p->doubled ? QStringLiteral(" DOPPIA") : QString());
            if (spherical)
                seams += QStringLiteral(" | pareti a pixel %1, posto per %2").arg(gl->m_vol.crossingsPeak, 0, 'f', 2)
                             .arg(double(gl->m_vol.crossingsNodes) / (w * h), 0, 'f', 2);
            if (!gl->objectVolumeError(1).isEmpty()) seams += QStringLiteral(" | ERRORE ") + gl->objectVolumeError(1);
        }
        m_lines.append(QStringLiteral("GIUDIZIO %1 | %2%3%4").arg(name, -60).arg(QLatin1String(kState[state]), -9).arg(seams)
                           .arg(animated ? QStringLiteral(" | animata") : QString()));
    }
}

void ScenarioTest::runVolumeInsideAudit()
{
    static const char *kState[4] = { "?", "chiusa", "chiusa (segno -)", "APERTA" };
    QDirIterator it(m_root + QStringLiteral("/surfaces/Implicit"), { QStringLiteral("*.json") }, QDir::Files,
                    QDirIterator::Subdirectories);
    QStringList files;
    while (it.hasNext()) files << QDir(m_root).relativeFilePath(it.next());
    files.sort();
    GLWidget *gl = m_mw->ui->glWidget;
    for (const QString &rel : std::as_const(files)) {
        if (!buildScene(false, { rel })) continue;
        m_mw->selectSceneObjectFromUi(1);
        const bool shell = gl->objectAt(1)->renderMode == 1;
        const QString now = QString::fromLatin1(kState[volumeInsideOf(1)]);
        gl->grabFramebuffer().scaledToWidth(640, Qt::SmoothTransformation)
            .save(m_outDir + QStringLiteral("/inside-") + QFileInfo(rel).completeBaseName() + QStringLiteral(".png"));
        m_mw->applyImplicitShellMode(!shell);
        const QString other = QString::fromLatin1(kState[volumeInsideOf(1)]);
        m_lines.append(QStringLiteral("GIUDIZIO %1 | guscio %2 | pieno %3%4")
                           .arg(rel.mid(18), -52).arg(shell ? now : other).arg(shell ? other : now)
                           .arg(gl->objectAt(1)->volumeInside->failed ? QStringLiteral(" | NON COMPILA") : QString()));
    }
}

// IL VOLUME DENTRO UN OGGETTO NELLE SCENE CURVE (2026-12-14): per ora il ray
// marching, in H3 e in S3, nelle tre viste. Un gas uniforme di sola luce in una sfera: la luce di
// ogni pixel e' il gas del suo tratto dentro la sfera, che qui si calcola a mano.
//  - Perspective: la corda vera. Lungo il raggio cosh(distanza dal centro) =
//    C.w cosh s - (c . u) sinh s = k cosh(s - s0), con C il centro nella camera.
//  - Orthogonal e Half-space: la sfera e' una sfera anche nel modello, e il gas di
//    un tratto pesa come quello della scena (kOutsideFunc): 2 raggi per unita' della
//    palla; nel semispazio, per unita', 1 sotto l'altezza del centro, 1 / t sopra.
//  - S3: da dentro cos(distanza dal centro) = C.w cos s + (c . u) sin s lungo tutto
//    il giro, quindi anche l'altra immagine, con la luce che cala nella nebbia;
//    da fuori il gas e' 2 / (1 + |m|^2) per unita' nella stereografica, 1 nelle due
//    palle.
void ScenarioTest::runCurvedObjectVolumeScenarios()
{
    curvedSphereVolumeChecks(false);
    curvedSphereVolumeChecks(true);
    curvedMeshKindsVolumeChecks();
    curvedTorusVolumeChecks();
    curvedBigMeshVolumeChecks();
    curvedThinMeshVolumeChecks();
    overlappedMeshVolumeChecks();
}

// DENTRO IL TUBO DI UN TORO (segnalato dall'utente, 2026-12-14, in S3: ingrandito e con la
// camera dentro, blocchi e triangoli sbagliati). Un raggio esce dal tubo, lo riprende piu'
// in la', e in S3 fa tutto il giro: piu' di tre pareti a pixel. La luce di un gas uniforme
// contro la lunghezza del tratto dentro il toro, campionata lungo la geodetica; opaco, fino
// alla prima parete.
void ScenarioTest::curvedTorusVolumeChecks()
{
    using Space = MainWindow::SceneSpace;
    using Inside = SurfaceObject::VolumeInside;
    GLWidget *gl = m_mw->ui->glWidget;
    if (!buildScene(false, { QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json") })) return;
    m_mw->selectSceneObject(1);
    if (gl->isObjectRotating(1)) m_mw->onStopClicked();
    for (int i = 0; i < 40 && gl->volumeInsideState(*gl->m_objects[1]) == Inside::Unknown; ++i) wait(100);
    gl->setRotationQuat(QQuaternion());
    gl->setObjectPosition(QVector3D());
    const double A = gl->m_objects[1]->mathParams.x(), B = gl->m_objects[1]->mathParams.y();
    for (const Space space : { Space::SpaceH3, Space::SpaceS3 }) {
        const bool s3 = space == Space::SpaceS3;
        m_mw->switchSceneSpace(space);
        wait(400);
        gl->setSceneLattice(false);
        gl->setSphericalFogDensity(0.0);
        const double radius = gl->curvatureRadius();
        for (const double scale : { 1.0, 3.0, 8.0 })
            for (const bool along : { true, false })
                for (const bool opaque : { false, true }) {
                    gl->setObjectScale(float(scale));
                    gl->setAlpha(opaque ? 1.0f : 0.01f);
                    // Sull'asse del tubo, a guardare lungo di lui o di traverso.
                    const QVector3D eye(float(A * scale), 0.0f, 0.0f);
                    gl->setCurvedCameraLookAt(eye, along ? eye + QVector3D(-0.2f, 1.0f, 0.1f) : QVector3D(0.0f, 0.1f, 0.05f),
                                              QVector3D(0.0f, 0.0f, 1.0f), 0.0f);
                    gl->setObjectVolumeEnabled(1, true);
                    gl->setObjectVolumeCode(1, QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0); }\n"));
                    wait(500);
                    const QImage off = gl->grabFramebuffer();
                    constexpr int kStep = 16;
                    // Le distanze dentro il toro, in raggi.
                    const Curved::Space g = gl->curvedGeometry();
                    const Space4::Matrix toObject = g.inverse(gl->curvedObjectPlacement(1)) * gl->curvedViewer(gl->curvedCamera());
                    const double sigma = scale / radius;
                    QVector<double> gas;
                    double top = 0.0;
                    const double reach = s3 ? 2.0 * M_PI : std::max(3.0, 5.0 * sigma);
                    constexpr int kSamples = 1500;
                    for (int y = kStep / 2; y < off.height(); y += kStep)
                        for (int x = kStep / 2; x < off.width(); x += kStep) {
                            const double ex = ((x + 0.5) / off.width() * 2.0 - 1.0) / gl->m_projection(0, 0);
                            const double ey = (1.0 - (y + 0.5) / off.height() * 2.0) / gl->m_projection(1, 1);
                            const double n = std::sqrt(ex * ex + ey * ey + 1.0);
                            int in = 0;
                            for (int k = 0; k < kSamples; ++k) {
                                const double s = reach * (k + 0.5) / kSamples;
                                const double sn = s3 ? std::sin(s) : std::sinh(s), cs = s3 ? std::cos(s) : std::cosh(s);
                                const Space4::Vec4 q = toObject * Space4::Vec4{ sn * ex / n, sn * ey / n, -sn / n, cs };
                                const double len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
                                const double r = (s3 ? std::atan2(len, q.w) : std::asinh(len)) / sigma / std::max(len, 1e-12);
                                const double rho = std::hypot(q.x * r, q.y * r) - A;
                                const bool inside = rho * rho + q.z * r * q.z * r < B * B;
                                if (inside) ++in;
                                else if (opaque) break;
                            }
                            gas.append(reach * in / kSamples);
                            top = std::max(top, gas.last());
                        }
                    const double pPerRadius = 10.0 / sigma, e = 120.0 / 255.0 / (top * pPerRadius);
                    gl->setObjectVolumeCode(1, QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0, 0.0, %1, 0.0); }\n").arg(e, 0, 'g', 9));
                    wait(500);
                    const QImage on = gl->grabFramebuffer();
                    const QString tag = QStringLiteral("%1-%2-%3-%4").arg(s3 ? QStringLiteral("s3") : QStringLiteral("h3")).arg(int(scale))
                                            .arg(along ? QStringLiteral("lungo") : QStringLiteral("traverso"), opaque ? QStringLiteral("opaco") : QStringLiteral("vetro"));
                    on.save(m_outDir + QStringLiteral("/torus-inside-") + tag + QStringLiteral(".png"));
                    int wrong = 0, seen = 0, at = 0;
                    double worst = 0.0;
                    for (int y = kStep / 2; y < off.height(); y += kStep)
                        for (int x = kStep / 2; x < off.width(); x += kStep, ++at) {
                            if (qBlue(off.pixel(x, y)) > 130) continue;   // il riflesso: satura
                            ++seen;
                            const double d = std::abs(qBlue(on.pixel(x, y)) - qBlue(off.pixel(x, y)) - 120.0 * gas[at] / top);
                            worst = std::max(worst, d);
                            if (d > 8.0) ++wrong;
                        }
                    // (Di striscio a una parete il tratto salta: qualche punto scarta di piu'.)
                    check(gl->objectVolumeShown(1) && seen > 1000 && wrong <= seen / 100,
                          QStringLiteral("dentro il tubo del toro, %1: la luce e' quella del tratto (%2 punti, %3 sbagliati, scarto "
                                         "massimo %4 su 120; %5 pareti a pixel)")
                              .arg(tag).arg(seen).arg(wrong).arg(worst, 0, 'f', 1).arg(gl->m_vol.crossingsPeak, 0, 'f', 2));
                }
    }
}

// DA DENTRO UNA SUPERFICIE GRANDE (segnalato dall'utente, 2026-12-14, in S3: blocchi e
// triangoli senza gas): le pareti a pixel, di tutte e due le immagini, erano piu' di quante
// ne tenesse il buffer. Ora cresce quanto serve (GLWidget::readCrossingsPeak): l'immagine,
// da un buffer appena nato, deve diventare quella di un buffer abbondante.
void ScenarioTest::curvedBigMeshVolumeChecks()
{
    using Space = MainWindow::SceneSpace;
    using Inside = SurfaceObject::VolumeInside;
    GLWidget *gl = m_mw->ui->glWidget;
    const QString base = QStringLiteral("surfaces/Parametric/Surfaces/Equations/");
    for (const char *file : { "R3/Torus.json", "Non-orientables/Klein Bottle 3D.json" }) {
        if (!buildScene(false, { base + QLatin1String(file) })) continue;
        m_mw->selectSceneObject(1);
        if (gl->isObjectRotating(1)) m_mw->onStopClicked();
        for (int i = 0; i < 40 && gl->volumeInsideState(*gl->m_objects[1]) == Inside::Unknown; ++i) wait(100);
        gl->setAlpha(0.01f);
        gl->setObjectPosition(QVector3D());
        for (const Space space : { Space::Space3D, Space::SpaceH3, Space::SpaceS3 }) {
            const bool flat = space == Space::Space3D;
            if (!flat) m_mw->switchSceneSpace(space);
            wait(400);
            gl->setSceneLattice(false);
            gl->setSphericalFogDensity(0.0);
            gl->setObjectVolumeEnabled(1, true);
            const float radius = flat ? 4.0f : float(gl->curvatureRadius());
            for (const float scale : { 1.0f, 4.0f }) {
                gl->setObjectScale(scale);
                gl->setObjectVolumeCode(1, QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0, 0.0, %1, 0.0); }\n")
                                               .arg(0.1 / double(scale), 0, 'f', 5));
                const QVector3D eye(0.1f * radius, 0.2f, 0.1f);
                if (flat) gl->setCameraPos(eye);
                else gl->setCurvedCameraLookAt(eye, QVector3D(0.0f, 0.0f, -2.0f), QVector3D(0.0f, 1.0f, 0.0f), 0.0f);
                const auto shot = [&](float perPixel) {
                    gl->m_vol.crossingsPerPixel = perPixel;
                    gl->m_vol.crossingsSize = QSize();   // si rifa'
                    wait(500);
                    return gl->grabFramebuffer();
                };
                const QImage plenty = shot(24.0f);
                const QImage grown = shot(0.0f);
                const QString tag = QStringLiteral("%1-%2-%3").arg(QFileInfo(QLatin1String(file)).completeBaseName().toLower().replace(QLatin1Char(' '), QLatin1Char('-')),
                                                                  flat ? QStringLiteral("r3") : space == Space::SpaceS3 ? QStringLiteral("s3") : QStringLiteral("h3"))
                                        .arg(int(scale));
                grown.save(m_outDir + QStringLiteral("/big-") + tag + QStringLiteral(".png"));
                int holes = 0;
                for (int y = 0; y < grown.height(); y += 2)
                    for (int x = 0; x < grown.width(); x += 2)
                        if (std::abs(qBlue(grown.pixel(x, y)) - qBlue(plenty.pixel(x, y))) > 3) ++holes;
                check(holes == 0 && gl->objectVolumeShown(1),
                      QStringLiteral("da dentro, %1: nessuna parete persa (%2 punti diversi; %3 pareti a pixel, posto per %4)")
                          .arg(tag).arg(holes).arg(gl->m_vol.crossingsPeak, 0, 'f', 2)
                          .arg(double(gl->m_vol.crossingsNodes) / std::max(1, gl->m_vol.crossingsSize.width() * gl->m_vol.crossingsSize.height()), 0, 'f', 2));
            }
        }
    }

    // UNA SUPERFICIE CHE SI COPRE DUE VOLTE (Spheroid): il gas la riempie, da fuori e da
    // dentro, e una semplice (il toro) non si scambia per doppia.
    for (const char *file : { "R3/Spheroid.json", "R3/Torus.json" }) {
        const bool twice = QLatin1String(file).contains(QLatin1String("Spheroid"));
        if (!buildScene(false, { base + QLatin1String(file) })) continue;
        m_mw->selectSceneObject(1);
        if (gl->isObjectRotating(1)) m_mw->onStopClicked();
        for (int i = 0; i < 40 && gl->volumeInsideState(*gl->m_objects[1]) == Inside::Unknown; ++i) wait(100);
        gl->setObjectPosition(QVector3D());
        gl->setObjectScale(twice ? 2.0f : 1.0f);
        if (twice) gl->setRotationQuat(QQuaternion());
        for (const Space space : { Space::Space3D, Space::SpaceH3, Space::SpaceS3 }) {
            const bool flat = space == Space::Space3D;
            if (!flat) m_mw->switchSceneSpace(space);
            wait(400);
            gl->setSceneLattice(false);
            gl->setSphericalFogDensity(0.0);
            gl->setAlpha(0.05f);
            const float radius = flat ? 4.0f : float(gl->curvatureRadius());
            for (const bool within : { false, true }) {
                if (within && !twice) continue;
                const QVector3D eye = within ? QVector3D(0.05f, 0.7f, 0.1f) : QVector3D(0.2f, 0.3f, 1.8f * radius);   // l'asse di Spheroid a u = 0
                if (flat) gl->setCameraPos(eye);
                else gl->setCurvedCameraLookAt(eye, within ? QVector3D(0.05f, 0.7f, -3.0f) : QVector3D(), QVector3D(0.0f, 1.0f, 0.0f), 0.0f);
                gl->setObjectVolumeEnabled(1, true);
                gl->setObjectVolumeCode(1, QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0); }\n"));
                wait(600);
                const QImage off = gl->grabFramebuffer();
                gl->setObjectVolumeCode(1, QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0, 0.0, 0.5, 0.0); }\n"));
                wait(600);
                const QImage on = gl->grabFramebuffer();
                const QString tag = QStringLiteral("%1-%2%3").arg(twice ? QStringLiteral("spheroid") : QStringLiteral("torus"),
                                                                 flat ? QStringLiteral("r3") : space == Space::SpaceS3 ? QStringLiteral("s3") : QStringLiteral("h3"),
                                                                 within ? QStringLiteral("-inside") : QString());
                on.save(m_outDir + QStringLiteral("/twice-") + tag + QStringLiteral(".png"));
                int drawn = 0, lit = 0;
                const QRgb bg = off.pixel(3, 3);
                for (int y = 0; y < on.height(); y += 2)
                    for (int x = 0; x < on.width(); x += 2) {
                        if (!within && off.pixel(x, y) == bg) continue;
                        ++drawn;
                        if (qBlue(on.pixel(x, y)) > qBlue(off.pixel(x, y)) + 6) ++lit;
                    }
                const auto pairs = gl->m_objects[1]->volumePairs;
                check(pairs && pairs->doubled == twice && lit > (within ? 0.9995 : 0.99) * drawn,
                      QStringLiteral("%1: %2, il gas la riempie (%3 punti su %4)")
                          .arg(tag, pairs && pairs->doubled ? QStringLiteral("doppia") : QStringLiteral("semplice")).arg(lit).arg(drawn));
            }
        }
    }
}

// DA DENTRO UN CORRIDOIO SOTTILE DI S3 (segnalato dall'utente, 2026-12-25: triangoli senza
// gas): la mappa dell'interno (kMeshMap) e' grossolana e qualche pixel la legge a rovescio.
// Dentro lo e' la camera, per tutti: con una nebbia fitta e uniforme, opaco, ogni pixel e' nebbia.
void ScenarioTest::curvedThinMeshVolumeChecks()
{
    using Inside = SurfaceObject::VolumeInside;
    GLWidget *gl = m_mw->ui->glWidget;
    if (!buildScene(false, { QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json") })) return;
    m_mw->selectSceneObject(1);
    if (gl->isObjectRotating(1)) m_mw->onStopClicked();
    for (int i = 0; i < 40 && gl->volumeInsideState(*gl->m_objects[1]) == Inside::Unknown; ++i) wait(100);
    gl->setRotationQuat(QQuaternion());
    gl->setObjectPosition(QVector3D());
    m_mw->switchSceneSpace(MainWindow::SceneSpace::SpaceS3);
    wait(400);
    gl->setSceneLattice(false);
    gl->setSphericalFogDensity(0.0);
    gl->setAlpha(1.0f);
    gl->setObjectVolumeEnabled(1, true);
    gl->setObjectVolumeCode(1, QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0, 0.0, 400.0, 400.0); }\n"));
    const float A = float(gl->m_objects[1]->mathParams.x());
    for (const float scale : { 1.0f, 4.0f, 8.0f }) {
        gl->setObjectScale(scale);
        for (const float thin : { 0.03f, 0.01f }) {
            gl->m_objects[1]->mathParams.setY(thin);   // il raggio del tubo
            int holes = 0, seen = 0, shots = 0;
            for (int k = 0; k < 12; ++k) {
                const float a = 0.37f + float(k) * 0.5236f;
                const QVector3D eye = QVector3D(std::cos(a), std::sin(a), 0.0f) * (A * scale);
                const QVector3D ahead(-std::sin(a), std::cos(a), 0.05f * float(k % 3));
                gl->setCurvedCameraLookAt(eye, eye + ahead, QVector3D(0.0f, 0.0f, 1.0f), 0.0f);
                wait(k == 0 ? 500 : 120);
                const QImage on = gl->grabFramebuffer();
                int missing = 0;
                for (int y = 0; y < on.height(); y += 2)
                    for (int x = 0; x < on.width(); x += 2) {
                        ++seen;
                        if (qBlue(on.pixel(x, y)) < 200 || qRed(on.pixel(x, y)) > 60 || qGreen(on.pixel(x, y)) > 60) ++missing;
                    }
                if (missing > 0 && ++shots == 1)
                    on.save(m_outDir + QStringLiteral("/thin-s3-%1-%2.png").arg(int(scale)).arg(double(thin), 0, 'f', 2));
                holes += missing;
            }
            check(holes == 0 && gl->objectVolumeShown(1),
                  QStringLiteral("dentro un tubo sottile di S3, scala %1, raggio %2: nebbia dappertutto (%3 punti senza su %4, in %5 viste su 12)")
                      .arg(double(scale)).arg(double(thin)).arg(holes).arg(seen).arg(shots));
        }
    }

    // TRASPARENTE la regola di sopra non vale: contano tutti i tratti. Una superficie che si
    // copre due volte, da dentro: la luce varia piano, senza fasce che saltano.
    if (!buildScene(false, { QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Spheroid.json") })) return;
    m_mw->selectSceneObject(1);
    if (gl->isObjectRotating(1)) m_mw->onStopClicked();
    for (int i = 0; i < 40 && gl->volumeInsideState(*gl->m_objects[1]) == Inside::Unknown; ++i) wait(100);
    m_mw->switchSceneSpace(MainWindow::SceneSpace::SpaceS3);
    wait(300);
    gl->setSceneLattice(false);
    gl->setSphericalFogDensity(0.0);
    gl->setObjectPosition(QVector3D());
    gl->setObjectScale(3.0f * gl->m_objects[1]->scale);
    gl->setCurvedCameraLookAt(QVector3D(1.0f, 0.4f, 0.3f), QVector3D(0.0f, 0.0f, -2.0f), QVector3D(0.0f, 1.0f, 0.0f), 0.0f);
    gl->setAlpha(0.02f);
    gl->setObjectVolumeCode(1, QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0, 0.05, 0.0, 0.0); }\n"));
    wait(400);
    const QImage off = gl->grabFramebuffer();
    gl->setObjectVolumeEnabled(1, true);
    wait(600);
    const QImage on = gl->grabFramebuffer();
    on.save(m_outDir + QStringLiteral("/thin-s3-spheroid.png"));
    int jumps = 0, lit = 0;
    const auto gas = [&](int x, int y) { return qGreen(on.pixel(x, y)) - qGreen(off.pixel(x, y)); };
    for (int y = 0; y < on.height(); y += 2)
        for (int x = 2; x < on.width(); x += 2) {
            if (gas(x, y) > 2) ++lit;
            if (std::abs(gas(x, y) - gas(x - 2, y)) > 40) ++jumps;
        }
    check(lit > 1000 && jumps <= lit / 10000,
          QStringLiteral("trasparente e coperta due volte (Spheroid), da dentro in S3: la luce del gas varia piano (%1 salti su %2 punti)")
              .arg(jumps).arg(lit));
    // Opaca, sull'asse (dentro) e di fianco (fuori): nebbia dappertutto, o da nessuna parte.
    gl->setAlpha(1.0f);
    gl->setRotationQuat(QQuaternion());
    gl->setObjectScale(2.0f);
    for (const bool within : { true, false }) {
        gl->setCurvedCameraLookAt(QVector3D(0.02f, within ? 0.7f : -0.9f, 0.02f), QVector3D(0.05f, within ? 0.7f : 0.0f, within ? -3.0f : 0.0f),
                                  QVector3D(0.0f, 1.0f, 0.0f), 0.0f);
        gl->setObjectVolumeCode(1, QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0); }\n"));
        wait(500);
        const QImage clear = gl->grabFramebuffer();
        gl->setObjectVolumeCode(1, QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0, 0.0, 400.0, 400.0); }\n"));
        wait(500);
        const QImage fog = gl->grabFramebuffer();
        fog.save(m_outDir + QStringLiteral("/thin-s3-spheroid-opaque-%1.png").arg(within ? QStringLiteral("in") : QStringLiteral("out")));
        int wrong = 0, seen = 0;
        for (int y = 0; y < fog.height(); y += 2)
            for (int x = 0; x < fog.width(); x += 2) {
                ++seen;
                const QRgb c = fog.pixel(x, y);
                const bool full = qBlue(c) > 200 && qRed(c) < 60 && qGreen(c) < 60;
                if (within ? !full : c != clear.pixel(x, y)) ++wrong;
            }
        check(wrong == 0, QStringLiteral("opaca e coperta due volte (Spheroid), in S3, camera %1: nebbia %2 (%3 punti sbagliati su %4)")
                              .arg(within ? QStringLiteral("dentro") : QStringLiteral("fuori"),
                                   within ? QStringLiteral("dappertutto") : QStringLiteral("da nessuna parte")).arg(wrong).arg(seen));
    }
}

// LE GIUNTURE FRA DUE MESH (segnalato dall'utente, 2026-12-26: labirinto di corridoi in H3,
// pixel senza gas agli imbocchi): una palla opaca fatta di due calotte che si accavallano in
// una fascia, dove il raggio passa due pareti e la parita' dice "fuori". Dal centro, con una
// nebbia fitta e uniforme, ogni pixel e' nebbia, in ogni spazio.
void ScenarioTest::overlappedMeshVolumeChecks()
{
    using Space = MainWindow::SceneSpace;
    using Inside = SurfaceObject::VolumeInside;
    GLWidget *gl = m_mw->ui->glWidget;
    const QString path = QStringLiteral("overlapped-caps");
    LibraryManager &lm = m_mw->m_libraryManager;
    if (!lm.getSurfaceByPath(path)) {
        const QJsonObject shape{ { QStringLiteral("type"), QStringLiteral("surface") },
                                 { QStringLiteral("name"), path },
                                 { QStringLiteral("steps"), 80 },
                                 { QStringLiteral("scriptCode"), QStringLiteral(
            "//MESH_BEGIN\nu: 0, 1, 80\nv: 0, 1, 80\n//MESH_END\n"
            "//MESH_BEGIN\nu: 0, 1, 80\nv: 0, 1, 80\n//MESH_END\n"
            "float th = mesh < 0.5 ? 1.7 * u : 3.14159265 - 1.7 * u;\n"
            "float r = mesh < 0.5 ? 1.0 : 0.995;\n"
            "float a = 6.28318531 * v;\n"
            "return vec4(r * sin(th) * cos(a), r * sin(th) * sin(a), r * cos(th), 0.0);\n") } };
        LibraryItem d = lm.parseJsonObject(shape, LibraryType::Surface, path);
        d.filePath = path;
        lm.m_surfaces.append(d);
    }
    if (!buildScene(false, {})) return;
    m_mw->addShapeToScene(path);
    wait(500);
    if (gl->objectCount() != 2) { check(false, QStringLiteral("le due calotte entrano nella scena")); return; }
    m_mw->selectSceneObject(1);
    for (int i = 0; i < 40 && gl->volumeInsideState(*gl->m_objects[1]) == Inside::Unknown; ++i) wait(100);
    for (const Space space : { Space::Space3D, Space::SpaceH3, Space::SpaceS3 }) {
        const bool r3 = space == Space::Space3D;
        if (!r3) m_mw->switchSceneSpace(space);
        wait(400);
        gl->setSceneLattice(false);
        gl->setObjectPosition(QVector3D());
        gl->setObjectScale(1.0f);
        gl->setAlpha(1.0f);
        gl->setObjectVolumeEnabled(1, true);
        gl->setObjectVolumeCode(1, QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0, 0.0, 400.0, 400.0); }\n"));
        // Verso la fascia, che attraversa tutta l'immagine.
        gl->setRotationQuat(r3 ? QQuaternion::fromAxisAndAngle(1.0f, 0.0f, 0.0f, 90.0f) : QQuaternion());
        if (r3) gl->setCameraPos(QVector3D(0.0f, 0.0f, 0.3f));
        else gl->setCurvedCameraLookAt(QVector3D(), QVector3D(0.0f, 1.0f, 0.0f), QVector3D(0.0f, 0.0f, 1.0f), 0.0f);
        wait(700);
        const QImage on = gl->grabFramebuffer();
        const QString name = r3 ? QStringLiteral("R3") : space == Space::SpaceH3 ? QStringLiteral("H3") : QStringLiteral("S3");
        on.save(m_outDir + QStringLiteral("/overlapped-caps-%1.png").arg(name));
        int holes = 0, seen = 0;
        for (int y = 0; y < on.height(); y += 2)
            for (int x = 0; x < on.width(); x += 2) {
                ++seen;
                if (qBlue(on.pixel(x, y)) < 200 || qRed(on.pixel(x, y)) > 60 || qGreen(on.pixel(x, y)) > 60) ++holes;
            }
        check(holes == 0 && gl->objectVolumeShown(1),
              QStringLiteral("dentro due calotte che si accavallano, in %1: nebbia dappertutto (%2 punti senza su %3)")
                  .arg(name).arg(holes).arg(seen));
    }
}

// TUBI, PIU' MESH, NON ORIENTABILI, DA SCRIPT: il gas nelle scene curve, in ogni vista.
void ScenarioTest::curvedMeshKindsVolumeChecks()
{
    using Space = MainWindow::SceneSpace;
    using Inside = SurfaceObject::VolumeInside;
    GLWidget *gl = m_mw->ui->glWidget;
    const QString base = QStringLiteral("surfaces/Parametric/");
    for (const char *file : { "Surfaces/Equations/Non-orientables/Klein Bottle 3D.json", "Surfaces/Tubes/Trefoil Tube.json",
                              "Solid Curves/Single Curves/Trefoil Knot.json", "Surfaces/Multi Meshes/R3/Nested Tori.json",
                              "Solid Curves/Multi Curves/Borromean Rings.json" }) {
        if (!buildScene(false, { base + QLatin1String(file) })) continue;
        m_mw->selectSceneObject(1);
        if (gl->isObjectRotating(1)) m_mw->onStopClicked();
        for (int i = 0; i < 40 && gl->volumeInsideState(*gl->m_objects[1]) == Inside::Unknown; ++i) wait(100);
        const float scale = gl->m_objects[1]->scale;
        for (const Space space : { Space::Space3D, Space::SpaceH3, Space::SpaceS3 }) {
            const bool r3 = space == Space::Space3D;
            if (!r3) m_mw->switchSceneSpace(space);
            wait(400);
            gl->setSceneLattice(false);
            gl->setObjectPosition(QVector3D());
            gl->setObjectScale(scale);
            gl->setAlpha(0.05f);
            gl->setObjectVolumeEnabled(1, true);
            if (r3) gl->setCameraPos(QVector3D(0.0f, 0.0f, 8.8f));
            else gl->setCurvedCameraLookAt(QVector3D(0.0f, 0.0f, float(2.2 * gl->curvatureRadius())), QVector3D(),
                                           QVector3D(0.0f, 1.0f, 0.0f), 0.0f);
            QStringList got;
            bool good = true;
            for (const int mode : { int(GLWidget::Perspective4D), int(GLWidget::Ortho4D), int(GLWidget::PerspectiveWide4D) }) {
                if (r3 && mode != GLWidget::Perspective4D) continue;
                gl->setProjectionMode(mode);
                m_mw->updateProjectionButtonText();
                gl->setObjectVolumeCode(1, QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0); }\n"));
                wait(300);
                const QImage off = gl->grabFramebuffer();
                gl->setObjectVolumeCode(1, QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0, 0.1, 0.0, 0.0); }\n"));
                wait(300);
                const QImage on = gl->grabFramebuffer();
                on.save(m_outDir + QStringLiteral("/curved-mesh-%1-%2-%3.png")
                                       .arg(QFileInfo(QLatin1String(file)).completeBaseName().toLower().replace(QLatin1Char(' '), QLatin1Char('-')))
                                       .arg(r3 ? QStringLiteral("r3") : space == Space::SpaceS3 ? QStringLiteral("s3") : QStringLiteral("h3"))
                                       .arg(mode));
                int lit = 0, drawn = 0;
                const QRgb bg = off.pixel(3, 3);
                for (int y = 0; y < on.height(); y += 4)
                    for (int x = 0; x < on.width(); x += 4) {
                        if (qGreen(on.pixel(x, y)) > qGreen(off.pixel(x, y)) + 6) ++lit;
                        if (off.pixel(x, y) != bg) ++drawn;
                    }
                good = good && gl->objectVolumeShown(1) && gl->objectVolumeError(1).isEmpty() && lit > std::max(5, drawn / 100)
                       && lit <= drawn + drawn / 20;
                got << QStringLiteral("%1 su %2").arg(lit).arg(drawn);
            }
            gl->setProjectionMode(GLWidget::Perspective4D);
            m_mw->updateProjectionButtonText();
            check(good, QStringLiteral("%1 in %2: il gas nelle tre viste (punti accesi su disegnati: %3) %4")
                            .arg(QLatin1String(file), r3 ? QStringLiteral("R3") : space == Space::SpaceS3 ? QStringLiteral("S3") : QStringLiteral("H3"),
                                 got.join(QStringLiteral(", ")), gl->objectVolumeError(1)));
        }
    }
}

void ScenarioTest::curvedSphereVolumeChecks(bool mesh)
{
    using Space = MainWindow::SceneSpace;
    GLWidget *gl = m_mw->ui->glWidget;
    const QString sphere = mesh ? QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Sphere.json")
                                : QStringLiteral("surfaces/Implicit/3D/Sphere.json");
    if (!buildSceneOn(false, sphere)) return;
    if (gl->isObjectRotating(1)) m_mw->onStopClicked();
    m_mw->selectSceneObject(1);
    gl->setSpinSpeed(0.0f);
    const auto shot = [&](const QString &file) {
        wait(300);
        const QImage img = gl->grabFramebuffer();
        if (!file.isEmpty()) img.save(m_outDir + QLatin1Char('/') + file);
        return img;
    };
    const QString none = QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0); }\n");
    const QString gasAndStars = QStringLiteral(
        "vec4 volume(vec3 p) { return vec4(0.0, 3.0, 2.0, 0.6); }\n"
        "float star(vec3 cell, out vec3 pos, out vec3 color) { pos = vec3(0.5); color = vec3(1.0); return 2.0; }\n");
    const QString onlyStars = QStringLiteral(
        "vec4 volume(vec3 p) { return vec4(0.0); }\n"
        "float star(vec3 cell, out vec3 pos, out vec3 color) { pos = vec3(0.5); color = vec3(1.0); return 2.0; }\n");
    // Acceso coi comandi veri, in R3. (Di una mesh la sonda del bordo aspetta che la
    // geometria si fermi.)
    m_mw->selectSceneObjectFromUi(1);
    wait(mesh ? 1500 : 400);
    m_mw->m_radioVolume->click();
    wait(100);
    if (!m_mw->m_scene.volume.enabled) m_mw->ui->chkBoxTexture->click();
    wait(400);
    gl->setObjectScale(3.0f);

    for (const Space space : { Space::SpaceH3, Space::SpaceS3 }) {
    const bool s3 = space == Space::SpaceS3;
    const QString sp = (mesh ? QStringLiteral("mesh, ") : QString()) + (s3 ? QStringLiteral("S3") : QStringLiteral("H3"));
    m_mw->switchSceneSpace(space);
    wait(500);
    gl->setSceneLattice(false);
    if (s3) gl->setSphericalFogDensity(0.0);
    check(gl->objectVolumeHasInside(1) && gl->objectVolumeShown(1)
              && m_mw->m_radioVolume->isVisibleTo(m_mw->ui->panelBackgroundTarget),
          QStringLiteral("sfera in %2: ha un dentro, il suo volume resta acceso cambiando spazio, e "
                         "c'e' il radio Volume (%1)").arg(gl->objectVolumeError(1), sp));
    const double radius = gl->curvatureRadius();
    const auto lookFrom = [&](const QVector3D &radii) {
        gl->setCurvedCameraLookAt(radii * float(radius), QVector3D(), QVector3D(0.0f, 1.0f, 0.0f), 0.0f);
    };

    struct View {
        const char *name;
        int mode;
        QVector3D camera;      // raggi
        QVector3D position;    // unita' della scena
        float scale;
        double fog = 0.0;      // S3, per raggio
    };
    const QVector3D side(2.0f, 1.0f, -3.0f);
    const QList<View> viewsH3 = {
        { "Perspective", GLWidget::Perspective4D, QVector3D(0.0f, 0.0f, 2.5f), QVector3D(), 3.0f },
        { "Perspective, di lato", GLWidget::Perspective4D, QVector3D(0.5f, 0.3f, 2.0f), side, 3.0f },
        { "Perspective, da dentro", GLWidget::Perspective4D, QVector3D(0.1f, 0.0f, 0.3f), QVector3D(), 3.0f },
        { "Orthogonal", GLWidget::Ortho4D, QVector3D(0.0f, 0.0f, 2.0f), QVector3D(), 3.0f },
        // (La mesh piu' piccola: a 6 le sue faccette si vedono, e la luce e' la loro.)
        { "Orthogonal, di lato", GLWidget::Ortho4D, QVector3D(0.5f, 0.3f, 2.0f), side * 1.5f, mesh ? 2.5f : 6.0f },
        { "Half-space", GLWidget::PerspectiveWide4D, QVector3D(0.0f, 0.0f, 2.0f), QVector3D(), 3.0f },
        { "Half-space, di lato", GLWidget::PerspectiveWide4D, QVector3D(0.5f, 0.3f, 2.0f), side, 3.0f },
    };
    // In S3 anche un oggetto dietro la camera, che si vede davanti con l'altra
    // immagine, e la nebbia.
    const QList<View> viewsS3 = {
        { "Perspective", GLWidget::Perspective4D, QVector3D(0.0f, 0.0f, 2.0f), QVector3D(), 3.0f },
        { "Perspective, di lato", GLWidget::Perspective4D, QVector3D(0.3f, 0.2f, 1.6f), side, 3.0f },
        { "Perspective, dietro la camera", GLWidget::Perspective4D, QVector3D(0.0f, 0.0f, 0.6f), QVector3D(0.6f, 0.3f, 8.0f), 2.5f },
        { "Perspective, nella nebbia", GLWidget::Perspective4D, QVector3D(0.0f, 0.0f, 1.4f), QVector3D(), 2.5f, 0.3 },
        { "Perspective, da dentro", GLWidget::Perspective4D, QVector3D(0.1f, 0.0f, 0.3f), QVector3D(), 3.0f },
        // Ingrandita, da dentro: vicino alla parete, e oltre mezzo spazio (segnalato
        // dall'utente, 2026-12-14).
        { "Perspective, da dentro alla parete", GLWidget::Perspective4D, QVector3D(0.3f, 0.2f, 0.6f), QVector3D(), 3.0f },
        { "Perspective, da dentro 6", GLWidget::Perspective4D, QVector3D(0.6f, 0.3f, 1.0f), QVector3D(), 6.0f },
        { "Perspective, da dentro 9", GLWidget::Perspective4D, QVector3D(0.2f, 0.0f, 0.3f), QVector3D(), 9.0f },
        { "Perspective, da dentro 9 alla parete", GLWidget::Perspective4D, QVector3D(0.5f, 0.3f, 2.1f), QVector3D(), 9.0f },
        { "Perspective, da dentro 11", GLWidget::Perspective4D, QVector3D(1.0f, 0.3f, 1.2f), QVector3D(1.0f, 0.0f, 0.0f), 11.0f },
        // La sfera attorno all'antipodo della camera: si vede in ogni direzione.
        { "Perspective, attorno all'antipodo", GLWidget::Perspective4D, QVector3D(0.0f, 0.0f, 1.0f),
          QVector3D(0.3f, 0.0f, float((1.0 - M_PI) * radius)), 2.5f },
        { "Stereographic", GLWidget::PerspectiveWide4D, QVector3D(0.0f, 0.0f, 1.5f), QVector3D(), 3.0f },
        { "Stereographic, di lato", GLWidget::PerspectiveWide4D, QVector3D(0.3f, 0.2f, 1.5f), side, 3.0f },
        // E attorno all'antipodo del centro della scena, all'infinito del modello.
        { "Stereographic, all'infinito", GLWidget::PerspectiveWide4D, QVector3D(0.0f, 0.0f, 2.6f),
          QVector3D(0.0f, 0.3f, float(-0.95 * M_PI * radius)), 5.0f },
        { "Orthogonal", GLWidget::Ortho4D, QVector3D(0.0f, 0.0f, 1.5f), QVector3D(), 3.0f },
        { "Orthogonal, fra le due palle", GLWidget::Ortho4D, QVector3D(0.0f, 0.0f, 1.5f), QVector3D(5.5f, 1.0f, 1.0f), 3.0f },
    };
    QList<View> views = s3 ? viewsS3 : viewsH3;
    // Le pose ingrandite: solo per la mesh (trasparente e da dentro, il ray marching
    // impiega secondi a fotogramma).
    if (!mesh)
        views.removeIf([](const View &v) { return QLatin1String(v.name).startsWith(QLatin1String("Perspective, da dentro ")); });
    double fog = 0.0;

    // I raggi del tratto di ogni pixel (a passo kStep) dentro la sfera.
    constexpr int kStep = 4;
    // cut: le colonne di una palla di S3 che cominciano gia' dentro la sfera, a
    // cavallo dell'equatore: l'orlo della palla la taglia, e dal taglio si vede dentro.
    QVector<bool> cut;
    const auto expected = [&](const QSize &size, double rho) {
        QVector<double> gas;
        cut.clear();
        const Space4::Vec4 c = gl->objectCentreInView(1);
        const bool ball = !s3 && gl->projectionMode == GLWidget::Ortho4D;
        const bool half = !s3 && gl->projectionMode == GLWidget::PerspectiveWide4D;
        const QMatrix4x4 toChart = half ? gl->halfSpaceView().inverted() : QMatrix4x4();
        const QMatrix4x4 proj = half ? gl->m_projection * toChart : gl->m_projection;
        // Da fuori la sfera nel modello: centro e raggio.
        double cx = 0.0, cy = 0.0, cz = 0.0, r = 0.0;
        if (ball) {
            const double n = std::sqrt(c.x * c.x + c.y * c.y + c.z * c.z), R = std::asinh(n);
            const double z1 = std::tanh(0.5 * (R - rho)), z2 = std::tanh(0.5 * (R + rho));
            const double k = n > 1e-12 ? 0.5 * (z1 + z2) / n : 0.0;
            cx = c.x * k; cy = c.y * k; cz = c.z * k;
            r = 0.5 * (z2 - z1);
        } else if (half) {
            const double s = c.w - c.y;
            cx = c.x / s; cy = std::cosh(rho) / s; cz = c.z / s;
            r = std::sinh(rho) / s;
        }
        for (int y = 0; y < size.height(); y += kStep)
            for (int x = 0; x < size.width(); x += kStep) {
                const double ex = ((x + 0.5) / size.width() * 2.0 - 1.0) / proj(0, 0);
                const double ey = (1.0 - (y + 0.5) / size.height() * 2.0) / proj(1, 1);
                double len = 0.0;
                bool open = false;
                if (s3 && gl->projectionMode == GLWidget::Perspective4D) {
                    const double n = std::sqrt(ex * ex + ey * ey + 1.0);
                    const double b = (c.x * ex + c.y * ey - c.z) / n;
                    const double q = std::cos(rho) / std::hypot(c.w, b);
                    if (q < 1.0) {
                        const double h = std::acos(std::max(q, -1.0)), s0 = std::atan2(b, c.w);
                        for (int turn = -1; turn <= 1; ++turn) {
                            const double a0 = std::max(0.0, s0 - h + 2.0 * M_PI * turn);
                            const double a1 = std::min(2.0 * M_PI, s0 + h + 2.0 * M_PI * turn);
                            if (a1 > a0) len += fog > 0.0 ? (std::exp(-fog * a0) - std::exp(-fog * a1)) / fog : a1 - a0;
                        }
                    }
                } else if (s3 && gl->projectionMode == GLWidget::Ortho4D) {
                    // La semisfera della palla del pixel (la destra specchiata).
                    const bool right = ex > 0.0;
                    const double px = right ? GLWidget::kS3ChartBallCentre - ex : ex + GLWidget::kS3ChartBallCentre;
                    const double h2 = 1.0 - px * px - ey * ey;
                    if (h2 > 0.0) {
                        constexpr int kParts = 400;
                        const double h = std::sqrt(h2), k = std::cos(rho);
                        int in = 0;
                        for (int i = 0; i < kParts; ++i) {
                            const double z = h * (2.0 * (i + 0.5) / kParts - 1.0);
                            const double w = std::sqrt(std::max(0.0, h2 - z * z)) * (right ? -1.0 : 1.0);
                            if (c.x * px + c.y * ey + c.z * z + c.w * w > k) ++in;
                        }
                        len = 2.0 * h * in / kParts;
                        open = c.x * px + c.y * ey + c.z * h > k - 0.01;
                    }
                } else if (s3) {
                    // cos(distanza) = (2 c . m + C.w (1 - |m|^2)) / (1 + |m|^2) > cos rho: in z
                    // e' un trinomio; il gas 2 / (1 + |m|^2) e' un arcotangente.
                    const double k = std::cos(rho), r2 = ex * ex + ey * ey;
                    const double A = c.w + k, B = c.z, D = 2.0 * (c.x * ex + c.y * ey) + c.w * (1.0 - r2) - k * (1.0 + r2);
                    const double disc = B * B + A * D;   // -A z^2 + 2 B z + D > 0
                    const double g = std::sqrt(1.0 + r2), root = std::sqrt(std::max(0.0, disc));
                    if (A > 0.0 && disc > 0.0) {
                        len = 2.0 / g * (std::atan((B + root) / A / g) - std::atan((B - root) / A / g));
                    } else if (A < 0.0) {
                        // Attorno all'antipodo del centro: tutta la colonna (fino a 50, dove finisce
                        // il modello), meno il pezzo fra le due radici.
                        open = true;
                        len = 4.0 / g * std::atan(50.0 / g);
                        if (disc > 0.0) len -= 2.0 / g * (std::atan((B - root) / A / g) - std::atan((B + root) / A / g));
                    }
                } else if (ball) {
                    const double h2 = r * r - (ex - cx) * (ex - cx) - (ey - cy) * (ey - cy);
                    if (h2 > 0.0) len = 4.0 * std::sqrt(h2);
                } else if (half) {
                    const QVector3D p0 = toChart.map(QVector3D(float(ex), float(ey), 0.0f));
                    const QVector3D d = toChart.mapVector(QVector3D(0.0f, 0.0f, 1.0f));
                    const double qx = p0.x() - cx, qy = p0.y() - cy, qz = p0.z() - cz;
                    const double b = qx * d.x() + qy * d.y() + qz * d.z();
                    const double h2 = b * b - (qx * qx + qy * qy + qz * qz) + r * r;
                    if (h2 > 0.0) {
                        const double h = std::sqrt(h2);
                        for (int i = 0; i < 200; ++i) {
                            const double t = p0.y() + d.y() * (-b - h + 2.0 * h * (i + 0.5) / 200.0);
                            len += 2.0 * h / 200.0 * std::min(1.0, 1.0 / t);
                        }
                    }
                } else {
                    const double n = std::sqrt(ex * ex + ey * ey + 1.0);
                    const double a = c.w, b = (c.x * ex + c.y * ey - c.z) / n;
                    const double q = std::cosh(rho) / std::sqrt(a * a - b * b);
                    if (q > 1.0) {
                        const double h = std::acosh(q), s0 = std::atanh(b / a);
                        len = std::max(0.0, s0 + h) - std::max(0.0, s0 - h);
                    }
                }
                gas.append(len);
                cut.append(open);
            }
        return gas;
    };
    const auto greens = [](const QImage &a, const QImage &b) {
        QVector<int> d;
        for (int y = 0; y < a.height(); y += kStep)
            for (int x = 0; x < a.width(); x += kStep) d.append(qGreen(a.pixel(x, y)) - qGreen(b.pixel(x, y)));
        return d;
    };
    // Il confronto: sull'orlo, dove la corda cresce di colpo, non si guarda.
    struct Fit { int covered = 0, wrong = 0, outside = 0; double worst = 0.0; };
    const auto compare = [](const QVector<int> &got, const QVector<double> &gas, double perRadius, double tolerance) {
        Fit f;
        double top = 0.0;
        for (double g : gas) top = std::max(top, g);
        for (int i = 0; i < got.size() && i < gas.size(); ++i) {
            if (gas[i] <= 0.0) { if (std::abs(got[i]) > 3) ++f.outside; continue; }
            if (gas[i] < 0.2 * top) continue;
            ++f.covered;
            const double off = std::abs(got[i] - gas[i] * perRadius);
            f.worst = std::max(f.worst, off);
            if (off > tolerance) ++f.wrong;
        }
        return f;
    };

    const float reach = gl->volumeReach();
    for (const View &v : views) {
        gl->setProjectionMode(v.mode);
        m_mw->updateProjectionButtonText();
        gl->setObjectScale(v.scale);
        gl->setObjectPosition(v.position);
        lookFrom(v.camera);
        fog = v.fog;
        if (s3) gl->setSphericalFogDensity(fog);
        const bool within = QLatin1String(v.name).contains(QLatin1String("dentro"));
        const QString name = QString::fromLatin1(v.name);
        const QString tag = name.toLower().remove(QLatin1Char(',')).replace(QLatin1Char(' '), QLatin1Char('-'))
                                + (s3 ? QStringLiteral("-s3") : QString()) + (mesh ? QStringLiteral("-mesh") : QString());

        // LA LUCE DEL GAS DELLA SFERA. Le pareti, appena visibili, ne tolgono un
        // centesimo ciascuna.
        gl->setAlpha(0.01f);
        gl->setObjectVolumeCode(1, none);
        const QImage empty = shot(QString());
        const double rho = double(v.scale) / radius;
        const QVector<double> gas = expected(empty.size(), rho);
        double top = 0.0;
        for (double g : gas) top = std::max(top, g);
        const double pPerRadius = 10.0 / rho;   // kObjectVolumeUnits, Scale 1: 10 di p a unita' dell'oggetto
        const double e = top > 0.0 ? 150.0 / 255.0 / (top * pPerRadius) : 0.0;
        gl->setObjectVolumeCode(1, QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0, %1, 0.0, 0.0); }\n").arg(e, 0, 'g', 9));
        const QImage lit = shot(QStringLiteral("curved-volume-%1.png").arg(tag));
        const Fit f = compare(greens(lit, empty), gas, 255.0 * e * pPerRadius * (within ? 0.99 : 0.98), 5.0);
        check(gl->objectVolumeShown(1) && f.covered > 500 && f.wrong <= f.covered / 1000 && f.outside == 0,
              sp + QStringLiteral(" %1: la luce del gas e' quella del tratto dentro la sfera (%2 punti, %3 sbagliati, "
                             "scarto massimo %4 su 150; fuori %5) %6")
                  .arg(name).arg(f.covered).arg(f.wrong).arg(f.worst, 0, 'f', 1).arg(f.outside).arg(gl->objectVolumeError(1)));

        // LE STELLE, solo dentro.
        gl->setAlpha(0.01f);
        gl->setObjectVolumeCode(1, onlyStars);
        const QVector<int> stars = greens(shot(QStringLiteral("curved-volume-%1-stars.png").arg(tag)), empty);
        int seen = 0, stray = 0;
        for (int i = 0; i < stars.size(); ++i)
            if (stars[i] > 30) { if (gas[i] > 0.0) ++seen; else ++stray; }
        check(seen > 20 && stray <= stars.size() / 100000, sp + QStringLiteral(" %1: le stelle della sfera solo dentro di lei (%2 punti, fuori %3)")
                                           .arg(name).arg(seen).arg(stray));

        // OPACA: da fuori il gas non si vede, da dentro si'.
        gl->setAlpha(1.0f);
        gl->setObjectVolumeCode(1, none);
        const QImage wall = shot(QString());
        gl->setObjectVolumeCode(1, gasAndStars);
        const QImage full = shot(QStringLiteral("curved-volume-%1-opaque.png").arg(tag));
        int changed = 0, at = 0;
        for (int y = 0; y < wall.height(); y += kStep)
            for (int x = 0; x < wall.width(); x += kStep, ++at) {
                const QRgb p = wall.pixel(x, y), q = full.pixel(x, y);
                if (!cut[at] && std::abs(qRed(p) - qRed(q)) + std::abs(qGreen(p) - qGreen(q)) + std::abs(qBlue(p) - qBlue(q)) > 6)
                    ++changed;
            }
        check(within ? changed > at / 2 : changed <= at / 100000,
              sp + QStringLiteral(" %1, opaca: il gas %2 (%3 punti cambiati)")
                  .arg(name, within ? QStringLiteral("davanti alla parete") : QStringLiteral("dentro non si vede")).arg(changed));

        // IL GAS DELLA SCENA RESTA FUORI: con la sfera vuota (Density a 0) manca la
        // luce del suo tratto.
        gl->setAlpha(0.01f);
        // Oltre la sfera, piu' lontana di 14 (la dissolvenza comincia a 15); in S3 il
        // giro intero, senza dissolvenza.
        gl->setVolumeReach(s3 ? 60.0f : 22.0f);
        const double scenePerRadius = radius * double(gl->volumeDensity()) / double(gl->volumeScale());
        // La luce del tratto piu' lungo, e quella di tutto il raggio che non satura.
        double level = 80.0, es = 0.0;
        gl->setObjectVolumeEnabled(1, false);
        QImage filled;
        for (int tries = 0; tries < 6; ++tries) {
            es = top > 0.0 ? level / 255.0 / (top * scenePerRadius) : 0.0;
            gl->setVolumeCode(QStringLiteral("vec4 volume(vec3 p) { return vec4(0.0, %1, 0.0, 0.0); }\n").arg(es, 0, 'g', 9));
            gl->setVolumeEnabled(true);
            filled = shot(QString());
            int brightest = 0;
            for (int y = 0; y < filled.height(); y += kStep)
                for (int x = 0; x < filled.width(); x += kStep) brightest = std::max(brightest, qGreen(filled.pixel(x, y)));
            if (brightest < 250) break;
            level *= 0.6;
        }
        gl->setObjectVolumeDensity(1, 0.0f);
        gl->setObjectVolumeEnabled(1, true);
        const QImage hollow = shot(QStringLiteral("curved-volume-%1-hollow.png").arg(tag));
        const Fit h = compare(greens(filled, hollow), gas, 255.0 * es * scenePerRadius * (within ? 0.99 : 0.98), std::max(3.0, 0.05 * level + 1.5));
        check(gl->volumeShown() && gl->volumeError().isEmpty() && h.covered > 500 && h.wrong <= h.covered / 1000 && h.outside == 0,
              sp + QStringLiteral(" %1, sfera vuota nel gas della scena: manca la luce del suo tratto (%2 punti, %3 "
                             "sbagliati, scarto massimo %4 su %7; fuori %5) %6")
                  .arg(name).arg(h.covered).arg(h.wrong).arg(h.worst, 0, 'f', 1).arg(h.outside).arg(gl->volumeError())
                  .arg(level, 0, 'f', 0));
        // E le stelle della scena: una dentro la sfera non si vede piu'.
        gl->setVolumeCode(onlyStars);
        const QVector<int> sceneStars = greens(shot(QStringLiteral("curved-volume-%1-scene-stars.png").arg(tag)), empty);
        int through = 0;
        for (int d : sceneStars) if (d > 30) ++through;
        check(gl->volumeError().isEmpty() && through > 20,
              sp + QStringLiteral(" %1: le stelle della scena attorno alla sfera vuota (%2 punti) %3")
                  .arg(name).arg(through).arg(gl->volumeError()));
        gl->setObjectVolumeDensity(1, 1.0f);
        gl->setVolumeEnabled(false);
        gl->setVolumeCode(QString());
    }
    gl->setVolumeReach(reach);
    gl->setObjectPosition(QVector3D());
    gl->setObjectVolumeCode(1, m_mw->m_scene.volume.code);

    // LE TEXTURE DELLA LIBRARY in due oggetti, col volume della scena acceso, nelle
    // tre viste: compilano, e le immagini e i tempi per l'occhio.
    {
        QString nebula, corona;
        for (const LibraryItem &it : m_mw->m_libraryManager.m_textures) {
            if (it.isVolume && it.name == QLatin1String("Nebula")) nebula = it.textureCode.isEmpty() ? it.scriptCode : it.textureCode;
            if (it.isVolume && it.name == QLatin1String("Corona Glow and Stars")) corona = it.textureCode.isEmpty() ? it.scriptCode : it.textureCode;
        }
        const QString other = shapePath(mesh ? QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json")
                                             : QStringLiteral("surfaces/Implicit/3D/Sphere with Two Handles.json"));
        if (!other.isEmpty()) m_mw->addShapeToScene(other);
        wait(600);
        const int count = gl->objectCount();
        for (int k = 1; k < count; ++k) {
            m_mw->selectSceneObject(k);
            gl->setObjectScale(k == 1 ? 3.0f : 1.5f);
            gl->setObjectPosition(k == 1 ? QVector3D() : QVector3D(4.0f, 1.0f, -1.0f));
            gl->setAlpha(0.15f);
            gl->setObjectVolumeCode(k, nebula);
            gl->setObjectVolumeEnabled(k, true);
        }
        wait(500);
        for (const View &v : std::as_const(views)) {
            if (!QStringList{ QStringLiteral("Perspective"), QStringLiteral("Perspective, da dentro"), QStringLiteral("Stereographic"),
                              QStringLiteral("Orthogonal"), QStringLiteral("Half-space") }.contains(QString::fromLatin1(v.name)))
                continue;
            gl->setProjectionMode(v.mode);
            m_mw->updateProjectionButtonText();
            lookFrom(v.camera);
            QStringList times;
            bool good = !nebula.isEmpty() && count == 3;
            const QString tag = QString::fromLatin1(v.name).toLower().remove(QLatin1Char(',')).replace(QLatin1Char(' '), QLatin1Char('-'))
                                + (s3 ? QStringLiteral("-s3") : QString()) + (mesh ? QStringLiteral("-mesh") : QString());
            for (const bool scene : { false, true }) {
                gl->setVolumeCode(corona);
                gl->setVolumeEnabled(scene);
                shot(QStringLiteral("curved-volume-%1-nebula%2.png").arg(tag, scene ? QStringLiteral("-scene") : QString()));
                QElapsedTimer clock;
                clock.start();
                for (int i = 0; i < 10; ++i) gl->grabFramebuffer();
                times << QString::number(clock.elapsed() / 10.0, 'f', 1);
                for (int k = 1; k < count; ++k) good = good && gl->objectVolumeShown(k) && gl->objectVolumeError(k).isEmpty();
                good = good && (!scene || (gl->volumeShown() && gl->volumeError().isEmpty()));
            }
            for (int k = 1; k < count; ++k) gl->setObjectVolumeEnabled(k, false);
            gl->setVolumeEnabled(false);
            wait(200);
            QElapsedTimer clock;
            clock.start();
            for (int i = 0; i < 10; ++i) gl->grabFramebuffer();
            for (int k = 1; k < count; ++k) gl->setObjectVolumeEnabled(k, true);
            check(good, sp + QStringLiteral(" %1: Nebula in due oggetti, senza e col volume della scena (%2 ms per fotogramma; "
                                       "senza volumi %3)").arg(QString::fromLatin1(v.name), times.join(QStringLiteral(", ")))
                            .arg(clock.elapsed() / 10.0, 0, 'f', 1));
        }
        while (gl->objectCount() > 2) m_mw->removeSceneObject(gl->objectCount() - 1);
        m_mw->selectSceneObject(1);
        gl->setObjectVolumeEnabled(1, true);
    }

    gl->setProjectionMode(GLWidget::Perspective4D);
    m_mw->updateProjectionButtonText();
    if (s3) gl->setSphericalFogDensity(GLWidget::kS3DefaultFogDensity);
    }

    m_mw->switchSceneSpace(Space::Space3D);
    wait(400);
    check(gl->objectVolumeShown(1), QStringLiteral("di nuovo in R3 il volume della sfera c'e' ancora"));
    gl->setObjectVolumeEnabled(1, false);
    gl->setAlpha(1.0f);
}

// I CORPI SOLIDI DI UN VOLUME (la funzione solid, 2027-01-01): una palla rossa
// nell'origine, larga piu' celle, nei tre spazi. Il suo disco e' quello vero della
// geometria (asin in R3, seni iperbolici in H3, seni in S3), senza buchi fra una
// cella e l'altra; copre la stella e l'oggetto dietro, un oggetto davanti la copre,
// il gas davanti le si somma, a Density 0 non c'e'. E dentro un oggetto.
void ScenarioTest::runVolumeSolidChecks()
{
    GLWidget *gl = m_mw->ui->glWidget;
    using Space = MainWindow::SceneSpace;
    m_lines.append(QStringLiteral("-- i corpi solidi di un volume --"));
    if (!buildScene(false, { QStringLiteral("surfaces/Implicit/3D/Sphere.json") })) return;
    if (gl->isObjectRotating(1)) m_mw->onStopClicked();
    m_mw->selectSceneObject(1);
    // Il raggio della palla in p, e il gas davanti (blu, che solo splende).
    const auto code = [](double radius, double gas) {
        return QStringLiteral(
            "vec4 volume(vec3 p) { return vec4(0.0, 0.0, %2, 0.0); }\n"
            "float star(vec3 cell, out vec3 pos, out vec3 color) { pos = vec3(0.3); color = vec3(1.0);"
            " return cell == vec3(0.0, 0.0, -4.0) ? 3.0 : 0.0; }\n"
            "float solid(vec3 cell, vec3 ro, vec3 rd, float t0, float t1, out vec4 color) {\n"
            "    color = vec4(0.0);\n"
            "    float b = dot(ro, rd), d = b * b - dot(ro, ro) + %1 * %1;\n"
            "    if (d < 0.0) return 0.0;\n"
            "    float s = -b - sqrt(d);\n"
            "    if (s < t0 || s > t1) return 0.0;\n"
            "    color = vec4(1.0, 0.0, 0.0, 1.0);\n"
            "    return s;\n"
            "}\n").arg(radius, 0, 'f', 4).arg(gas, 0, 'f', 4);
    };
    const auto shot = [&](const QString &file) {
        wait(300);
        const QImage img = gl->grabFramebuffer();
        img.save(m_outDir + QLatin1Char('/') + file);
        return img;
    };
    const auto isRed = [](const QColor &c) { return c.red() > 200 && c.green() < 60 && c.blue() < 60; };
    // I punti del disco (raggio in pixel) che non sono rossi, e i rossi di fuori.
    struct Disc {
        int holes = 0;
        int outside = 0;
        int inside = 0;
    };
    const auto disc = [&](const QImage &img, double r) {
        Disc n;
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x) {
                const double d = std::hypot(x + 0.5 - img.width() * 0.5, y + 0.5 - img.height() * 0.5);
                const bool red = isRed(img.pixelColor(x, y));
                if (d < r - 2.5) { ++n.inside; if (!red) ++n.holes; }
                else if (d > r + 2.5 && red) ++n.outside;
            }
        return n;
    };
    const float scaleWas = gl->volumeScale();
    for (const Space space : { Space::Space3D, Space::SpaceH3, Space::SpaceS3 }) {
        const bool curved = space != Space::Space3D, s3 = space == Space::SpaceS3;
        const QString sp = s3 ? QStringLiteral("S3") : curved ? QStringLiteral("H3") : QStringLiteral("R3");
        m_mw->switchSceneSpace(space);
        wait(400);
        gl->setSceneLattice(false);
        if (s3) gl->setSphericalFogDensity(0.0);
        // Le misure in U: il raggio di curvatura, o 5 in R3. Cinque p per U.
        const double u = curved ? double(gl->curvatureRadius()) : 5.0;
        const QVector3D eye(0.0f, 0.0f, float(1.2 * u));
        if (curved) {
            gl->setCurvedCameraLookAt(eye, QVector3D(), QVector3D(0.0f, 1.0f, 0.0f), 0.0f);
        } else {
            gl->setCameraPos(eye);
            gl->setCameraYaw(0.0f);
            gl->setCameraPitch(0.0f);
            gl->setCameraRoll(0.0f);
        }
        const auto place = [&](double z) {
            gl->setObjectScale(float(0.1 * u));
            gl->setObjectPosition(QVector3D(0.0f, 0.0f, float(z * u)));
        };
        gl->setAlpha(1.0f);
        place(-0.6);
        gl->setVolumeScale(float(u / 5.0));
        gl->setVolumeCode(code(1.7, 0.0));
        gl->setVolumeEnabled(true);
        const double density = gl->volumeDensity();
        const QImage ball = shot(QStringLiteral("volume-solid-%1.png").arg(sp));
        const double r = 1.7 / 5.0, d = 1.2;
        const double sine = s3 ? std::sin(r) / std::sin(d) : curved ? std::sinh(r) / std::sinh(d) : r / d;
        const double pixels = ball.height() * 0.5 * std::tan(std::asin(sine)) * double(gl->m_projection(1, 1));
        const Disc n = disc(ball, pixels);
        check(n.inside > 1000 && n.holes == 0 && n.outside == 0,
              QStringLiteral("%1: la palla solida e' il disco vero (raggio %2 pixel, %3 punti), senza buchi (%4) ne' "
                             "resti fuori (%5); copre la stella e l'oggetto dietro")
                  .arg(sp).arg(pixels, 0, 'f', 1).arg(n.inside).arg(n.holes).arg(n.outside));
        place(0.6);
        const QImage front = shot(QStringLiteral("volume-solid-%1-behind.png").arg(sp));
        const QPoint mid(front.width() / 2, front.height() / 2);
        check(!isRed(front.pixelColor(mid)) && isRed(front.pixelColor(mid.x() + int(0.9 * pixels), mid.y())),
              QStringLiteral("%1: un oggetto davanti copre la palla, attorno la si vede").arg(sp));
        place(-0.6);
        gl->setVolumeDensity(0.0f);
        const Disc none = disc(shot(QStringLiteral("volume-solid-%1-none.png").arg(sp)), pixels);
        check(none.holes == none.inside && none.outside == 0, QStringLiteral("%1: a Density 0 la palla non c'e'").arg(sp));
        gl->setVolumeDensity(float(density));
        // 0.05 di blu per unita' di p, su (1.2 - 0.34) * 5 = 4.3 unita'.
        gl->setVolumeCode(code(1.7, 0.05 / density));
        const QColor c = shot(QStringLiteral("volume-solid-%1-gas.png").arg(sp)).pixelColor(mid);
        check(c.red() > 250 && c.green() < 5 && std::abs(c.blue() - 255.0 * 0.05 * 4.3) < 6.0,
              QStringLiteral("%1: il gas davanti alla palla le si somma, quello dietro no (blu %2, atteso %3)")
                  .arg(sp).arg(c.blue()).arg(255.0 * 0.05 * 4.3, 0, 'f', 1));
        // LA NEBBIA DI S3 (segnalato dall'utente, 2027-01-01): la palla prende il
        // colore della nebbia, e cio' che sta dietro resta coperto. Il fondo
        // passava al suo posto, e con una superficie dietro si vedeva lei.
        // Uguale con l'oggetto dietro e senza, e del colore atteso.
        const double fogDensity = 0.5;
        const QVector3D fogColor = gl->m_bgColor;
        const auto fogged = [&](double distance) {
            const double clear = std::exp(-fogDensity * distance);
            return QColor::fromRgbF(float(clear + (1.0 - clear) * fogColor.x()), float((1.0 - clear) * fogColor.y()),
                                    float((1.0 - clear) * fogColor.z()));
        };
        const auto apart = [](const QColor &a, const QColor &b) {
            return std::max({ std::abs(a.red() - b.red()), std::abs(a.green() - b.green()), std::abs(a.blue() - b.blue()) });
        };
        if (s3) {
            gl->setSphericalFogDensity(fogDensity);
            gl->setVolumeCode(code(1.7, 0.0));
            const QColor over = shot(QStringLiteral("volume-solid-S3-fog.png")).pixelColor(mid);
            gl->setObjectScale(0.001f);
            const QColor alone = shot(QStringLiteral("volume-solid-S3-fog-alone.png")).pixelColor(mid);
            const QColor want = fogged(d - r);
            check(apart(over, want) <= 4 && apart(over, alone) <= 1,
                  QStringLiteral("S3 con la nebbia: la palla copre l'oggetto dietro (%1; senza oggetto %2; attesa %3)")
                      .arg(over.name(), alone.name(), want.name()));
            gl->setSphericalFogDensity(0.0);
        }
        gl->setVolumeEnabled(false);

        // DENTRO L'OGGETTO, trasparente: dieci p per raggio, la palla ne occupa meta'.
        gl->setObjectPosition(QVector3D());
        gl->setObjectScale(float(0.3 * u));
        gl->setAlpha(0.01f);
        gl->setObjectVolumeCode(1, code(5.0, 0.0));
        gl->setObjectVolumeEnabled(1, true);
        wait(600);
        const QImage in = shot(QStringLiteral("volume-solid-%1-object.png").arg(sp));
        int reds = 0, far = 0;
        for (int y = 0; y < in.height(); ++y)
            for (int x = 0; x < in.width(); ++x)
                if (isRed(in.pixelColor(x, y))) {
                    ++reds;
                    if (std::hypot(x - mid.x(), y - mid.y()) > 0.62 * pixels) ++far;
                }
        // 0.15 U contro 0.34: il disco e' di 0.44 - 0.45 volte.
        const double want = M_PI * std::pow(pixels * (0.15 / 0.34), 2);
        check(gl->objectVolumeShown(1) && far == 0 && std::abs(reds / want - 1.0) < 0.12,
              QStringLiteral("%1: la palla nel volume della sfera (%2 punti rossi, attesi circa %3; %4 lontani)")
                  .arg(sp).arg(reds).arg(want, 0, 'f', 0).arg(far));
        if (s3) {
            // Lo stesso con la nebbia, e un altro oggetto dietro: la palla e' a
            // 1.2 - 0.15 raggi.
            gl->setSphericalFogDensity(fogDensity);
            const int count = gl->objectCount();
            m_mw->duplicateSceneObject(1);
            wait(300);
            const int behind = gl->objectCount() - 1;
            m_mw->selectSceneObject(behind);
            gl->setObjectVolumeEnabled(behind, false);
            gl->setAlpha(1.0f);
            place(-0.6);
            const QColor c = shot(QStringLiteral("volume-solid-S3-object-fog.png")).pixelColor(mid);
            const QColor expected = fogged(1.2 - 0.15);
            check(behind == count && apart(c, expected) <= 6,
                  QStringLiteral("S3 con la nebbia: la palla dentro la sfera copre l'oggetto dietro (%1, attesa %2)")
                      .arg(c.name(), expected.name()));
            m_mw->removeSceneObject(behind);
            m_mw->selectSceneObject(1);
            gl->setSphericalFogDensity(0.0);
        }
        gl->setObjectVolumeEnabled(1, false);
        gl->setObjectVolumeCode(1, QString());
    }
    m_mw->switchSceneSpace(Space::Space3D);
    gl->setVolumeScale(scaleWas);
    gl->setVolumeCode(QString());
    wait(300);
}
