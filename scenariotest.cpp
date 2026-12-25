#include "scenariotest.h"

#include "mainwindow.h"
#include "videorecorder.h"
#include <QFileDialog>
#include <QCheckBox>
#include <QSpinBox>
#include <QDialogButtonBox>
#include "ui_mainwindow.h"
#include "camerapaths.h"
#include "glwidget.h"
#include "imagecapture.h"
#ifdef Q_OS_MACOS
#include "nativevideoencoder.h"
#endif
#include <QImageReader>
#include <QImageWriter>
#include <QComboBox>
#include "librarymanager.h"
#include "libraryfileoperations.h"
#include "libraryfolders.h"
#include "presetserializer.h"
#include "audiocontroller.h"
#include "shadercompilelog.h"
#include "surfaceengine.h"
#include "presetroundtrip.h"

#include <algorithm>
#include <limits>
#include <tuple>
#include <QApplication>
#include <QCryptographicHash>
#include <QDialog>
#include <QDir>
#include <QDirIterator>
#include <QEventLoop>
#include <QElapsedTimer>
#include <QAudioDecoder>
#include <QAudioBuffer>
#include <cmath>
#include <QFile>
#include <QJsonDocument>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QRegularExpression>
#include <QSettings>
#include <QTimer>
#include <QAbstractButton>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <rhi/qrhi.h>
#include <QPlainTextEdit>
#include <QWindow>
#include <QMenuBar>
#include <QBackingStore>
#include <qpa/qwindowsysteminterface.h>
#include <QtGui/private/qeventpoint_p.h>
#include <QTouchEvent>
#include <QStyleHints>
#include <QPushButton>
#include <QSlider>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QTabBar>
#include <functional>
#include <QTreeWidgetItemIterator>
#include <QTemporaryDir>

namespace {
const char *kParametricRecord = "records/Animations/Parametric/Surfaces/Equations/R3/Dynamic Mobius Band.json";
const char *kImplicitRecord   = "records/Animations/Implicit/3D/Morphing Rosette.json";
const char *kMultiMeshRecord  = "records/Rotations/Parametric/Surfaces/Multi Meshes/Brieskorn-Pham (3,5).json";
QString onOff(bool b) { return b ? QStringLiteral("on") : QStringLiteral("off"); }

// La parte GRAFICA del codice di una texture: senza l'audio che viaggia con
// lei (blocchi SOUND_BEGIN..SOUND_END, righe //MUSIC: e //SYNTH:) e, con
// dropImage, senza il tag //IMG:. Stesse regole del Save (captureMotionState).
QString graphicsOf(QString c, bool dropImage)
{
    static const QRegularExpression blockRe(R"(//\s*SOUND_BEGIN.*?//\s*SOUND_END\n?)",
                                            QRegularExpression::DotMatchesEverythingOption
                                                | QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression lineRe(R"(^\s*//\s*(MUSIC:|SYNTH:|SOUND_BEGIN|SOUND_END).*$\n?)",
                                           QRegularExpression::MultilineOption
                                               | QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression imgRe(R"(^\s*//IMG:.*$\n?)", QRegularExpression::MultilineOption);
    while (c.contains(blockRe)) c.remove(blockRe);
    c.remove(lineRe);
    if (dropImage) c.remove(imgRe);
    return c.trimmed();
}

QString briefCode(const QString &c)
{
    if (c.isEmpty()) return QStringLiteral("(vuoto)");
    const QString first = c.section(QLatin1Char('\n'), 0, 0).simplified();
    return QStringLiteral("\"%1\" (%2 car.)").arg(first.left(40)).arg(c.size());
}
} // namespace

bool ScenarioTest::requested(const QStringList &args)
{
    return args.contains(QStringLiteral("--scenario-test"));
}

void ScenarioTest::start(MainWindow *mw, const QStringList &args)
{
    const int i = args.indexOf(QStringLiteral("--scenario-test"));
    const QString root = args.value(i + 1);
    const QString out  = args.value(i + 2);
    if (root.isEmpty() || out.isEmpty() || !QDir(root).exists()) {
        qCritical("uso: SurfaceExplorer --scenario-test <radice preset> <cartella uscita>");
        QTimer::singleShot(0, qApp, [] { QCoreApplication::exit(2); });
        return;
    }
    auto *t = new ScenarioTest(mw, QDir(root).absolutePath(), QDir(out).absolutePath());
    const int o = args.indexOf(QStringLiteral("--scenario-only"));
    if (o >= 0) t->m_only = args.value(o + 1);
    QTimer::singleShot(2000, t, &ScenarioTest::run);
}

ScenarioTest::ScenarioTest(MainWindow *mw, const QString &root, const QString &outDir)
    : QObject(mw), m_mw(mw), m_root(root), m_outDir(outDir)
{
    QDir().mkpath(m_outDir);
    // Popup modali: si annotano e si chiudono (reject = Annulla).
    auto *watcher = new QTimer(this);
    connect(watcher, &QTimer::timeout, this, [this] {
        QWidget *w = QApplication::activeModalWidget();
        if (!w || w == m_leaveOpen) return;
        QString desc = w->windowTitle();
        if (auto *mb = qobject_cast<QMessageBox *>(w)) desc += QStringLiteral(": ") + mb->text();
        if (m_acceptNextDialog && !qobject_cast<QMessageBox *>(w)) {
            if (auto *d = qobject_cast<QDialog *>(w)) {
                m_acceptNextDialog = false;
                m_lines.append(QStringLiteral("        dialogo confermato: ") + desc.simplified());
                d->accept();
                return;
            }
        }
        if (auto *mb = qobject_cast<QMessageBox *>(w); mb && !m_popupAnswer.isEmpty()) {
            m_lastPopupDisabled.clear();
            for (QAbstractButton *b : mb->buttons())
                if (!b->isEnabled()) m_lastPopupDisabled << b->text();
            for (QAbstractButton *b : mb->buttons()) {
                if (b->text() != m_popupAnswer) continue;
                // Un tasto spento non si preme (il click non farebbe nulla e il
                // popup resterebbe aperto): si annulla e lo si annota.
                if (!b->isEnabled()) {
                    m_lines.append(QStringLiteral("        popup, %1 SPENTO, annullato: ").arg(m_popupAnswer) + desc.simplified());
                    m_popupAnswer.clear();
                    for (QAbstractButton *c : mb->buttons())
                        if (mb->buttonRole(c) == QMessageBox::RejectRole) { c->click(); return; }
                    mb->reject();
                    return;
                }
                m_lines.append(QStringLiteral("        popup, %1: ").arg(m_popupAnswer) + desc.simplified());
                m_popupAnswer.clear();
                b->click();
                return;
            }
        }
        // Il popup "lavoro non salvato" durante una scelta in Library: l'utente
        // che vuole proseguire risponde "Don't save" (Annulla lascerebbe la
        // scena com'era, e il gesto in prova non avverrebbe).
        if (auto *mb = qobject_cast<QMessageBox *>(w); mb && m_discardOnPrompt) {
            for (QAbstractButton *b : mb->buttons()) {
                if (mb->buttonRole(b) == QMessageBox::DestructiveRole) {
                    ++m_discardPrompts;
                    m_lines.append(QStringLiteral("        popup, Don't save: ") + desc.simplified());
                    b->click();
                    return;
                }
            }
        }
        m_lastPopup = desc;
        if (auto *mb = qobject_cast<QMessageBox *>(w)) m_lastPopup += QStringLiteral(" | ") + mb->informativeText();
        if (desc.contains(QLatin1String("slowing down"))) m_watchdogFired = true;
        else ++m_popupsClosed;
        m_lines.append(QStringLiteral("        popup chiuso: ") + desc.simplified());
        if (auto *d = qobject_cast<QDialog *>(w)) d->reject();
        else w->close();
    });
    watcher->start(100);

    // Gli errori di compilazione degli shader non aprono sempre un popup: si
    // leggono dal log (vedi shadercompilelog.h) e si raccolgono a ogni verifica.
    ShaderCompileLog::install();

    // SENTINELLA: i gestori agganciati al textChanged dei campi di testo sono
    // pensati per la digitazione (scena modificata, tasti Run da riaccendere,
    // avviso di un altro dock). Load e reset devono scrivere quei campi a
    // segnali bloccati (setEqText, setRmText, setScriptText): un textChanged
    // emesso mentre li riempiono e' una scrittura a segnali vivi.
    Ui::MainWindow *ui = mw->ui;
    for (QPlainTextEdit *e : { ui->lineX, ui->lineY, ui->lineZ, ui->lineP,
                               ui->lineU, ui->lineV, ui->lineW,
                               ui->lineExplicitU, ui->lineExplicitV, ui->lineExplicitW,
                               ui->lnU, ui->lnV, ui->lnW, ui->lndU, ui->lndV, ui->lndW,
                               ui->lineConform, ui->lineEquation, ui->lineEquationCrossSection,
                               ui->lineTexture, ui->lineVariations, ui->txtScriptEditor,
                               ui->lineTubeX, ui->lineTubeY, ui->lineTubeZ, ui->lineTubeP }) {
        if (!e) continue;
        connect(e, &QPlainTextEdit::textChanged, this, [this, e] {
            if (!m_mw->m_populatingFields) return;
            QString section;
            for (int i = m_lines.size() - 1; i >= 0 && section.isEmpty(); --i)
                if (m_lines.at(i).startsWith(QLatin1String("=="))) section = m_lines.at(i);
            const QString entry = QStringLiteral("%1 (%2)").arg(e->objectName(), section);
            if (!m_liveWritesDuringLoad.contains(entry)) m_liveWritesDuringLoad << entry;
        });
    }
}

void ScenarioTest::wait(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

void ScenarioTest::check(bool ok, const QString &what)
{
    collectShaderErrors();   // con la sezione del gesto che li ha prodotti
    m_lines.append((ok ? QStringLiteral("OK       ") : QStringLiteral("FALLITO  ")) + what);
    if (!ok) ++m_failures;
    qInfo().noquote() << "[scenariotest]" << m_lines.last();
}

void ScenarioTest::runTubeScenarios()
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    SurfaceEngine *eng = gl->getEngine();
    // Il clic vero sulla linguetta: tabBarClicked (la conferma) e poi il cambio.
    auto clickSubTab = [&](int index) {
        emit ui->subTabParametric->tabBar()->tabBarClicked(index);
        ui->subTabParametric->setCurrentIndex(index);
        wait(1500);
    };
    auto fieldCurve = [&] {
        const MainWindow::TubeTexts &t = m_mw->m_scene.tube;
        return QStringList{ t.x, t.y, t.z, t.p };
    };
    auto engineCurve = [&] { return QStringList{ eng->tubeX(), eng->tubeY(), eng->tubeZ(), eng->tubeP() }; };
    auto radiusIs = [&](double thickness) {
        return qAbs(double(gl->tubeRadius()) - thickness * MainWindow::kTubeRadiusUnit) < 1e-4;
    };
    // Lo spessore come la tastiera: testo digitato e conferma (editingFinished).
    auto typeThickness = [&](const QString &text, bool confirm) {
        typeInField(ui->lineTubeThickness, text);
        if (confirm) { emit ui->lineTubeThickness->editingFinished(); wait(300); }
    };

    m_lines.append(QStringLiteral("== Tubi: sotto-tab Tubes del parametrico =="));
    m_discardOnPrompt = true;
    ui->tabModeSelector->setCurrentIndex(0);  wait(1500);

    // LINGUETTA TUBES: il trifoglio di default, gia' a schermo.
    clickSubTab(1);
    const MainWindow::TubeTexts def = MainWindow::defaultTubeTexts();
    check(m_mw->tubesShown() && eng->isTubeModeActive()
              && fieldCurve() == QStringList({ def.x, def.y, def.z, def.p }) && engineCurve() == fieldCurve(),
          QStringLiteral("linguetta Tubes -> il trifoglio di default a schermo, motore = campi"));
    check(m_mw->m_scene.tube.thickness == QLatin1String("1") && radiusIs(1.0)
              && ui->tubeThicknessSlider->value() == 100,
          QStringLiteral("linguetta Tubes -> spessore 1: raggio %1, slider %2")
              .arg(gl->tubeRadius()).arg(ui->tubeThicknessSlider->value()));
    check(!ui->btnRunParametric->isEnabled(),
          QStringLiteral("linguetta Tubes -> Run spento (il tubo a schermo e' gia' applicato)"));
    // isHidden, non isVisible: nel test il dock Equations e' chiuso.
    check(ui->vMinEdit->isHidden() && ui->wMinEdit->isHidden() && !ui->panelTubeThickness->isHidden()
              && ui->uMinEdit->isEnabled(),
          QStringLiteral("linguetta Tubes -> limiti v/w nascosti, Thickness visibile, limiti u accesi"));
    checkDirty(QStringLiteral("linguetta Tubes appena aperta"), false, false, false);

    // SPESSORE: lo slider subito, il campo alla conferma, massimo 3.
    ui->tubeThicknessSlider->setValue(150);  wait(300);
    check(radiusIs(1.5) && ui->lineTubeThickness->text() == QLatin1String("1.5"),
          QStringLiteral("slider dello spessore a 1.5 -> tubo subito, campo '%1'").arg(ui->lineTubeThickness->text()));
    checkDirty(QStringLiteral("spessore dallo slider"), true, false, false);
    typeThickness(QStringLiteral("2.5"), false);
    check(radiusIs(1.5), QStringLiteral("spessore 2.5 digitato e non confermato -> il tubo non cambia"));
    typeThickness(QStringLiteral("2.5"), true);
    check(radiusIs(2.5) && ui->tubeThicknessSlider->value() == 250,
          QStringLiteral("spessore 2.5 confermato -> tubo e slider"));
    // Il massimo e' dello SLIDER, non del campo (come le costanti): un valore
    // scritto piu' grande vale e allarga lo slider; tornati sotto, lo slider
    // torna al suo massimo standard. Sotto il minimo 0.01 si riporta a 0.01.
    typeThickness(QStringLiteral("7"), true);
    check(radiusIs(7.0) && ui->lineTubeThickness->text() == QLatin1String("7")
              && ui->tubeThicknessSlider->maximum() == 700 && ui->tubeThicknessSlider->value() == 700,
          QStringLiteral("spessore 7 confermato -> vale 7, slider allargato (max %1)")
              .arg(ui->tubeThicknessSlider->maximum()));
    typeThickness(QStringLiteral("2"), true);
    check(radiusIs(2.0) && ui->tubeThicknessSlider->maximum() == 300,
          QStringLiteral("spessore 2 confermato -> slider di nuovo a max 3 (max %1)")
              .arg(ui->tubeThicknessSlider->maximum()));
    typeThickness(QStringLiteral("0"), true);
    check(radiusIs(0.01) && ui->lineTubeThickness->text() == QLatin1String("0.01")
              && ui->tubeThicknessSlider->value() == 1,
          QStringLiteral("spessore 0 confermato -> riportato al minimo 0.01 (campo '%1')")
              .arg(ui->lineTubeThickness->text()));
    // Campo svuotato + Invio: torna al default 1 (campo, slider e tubo).
    typeInField(ui->lineTubeThickness, QString());
    pressEnter(ui->lineTubeThickness);
    check(ui->lineTubeThickness->text() == QLatin1String("1") && ui->tubeThicknessSlider->value() == 100
              && radiusIs(1.0),
          QStringLiteral("spessore svuotato, Invio -> riportato a 1 (campo '%1', slider %2)")
              .arg(ui->lineTubeThickness->text()).arg(ui->tubeThicknessSlider->value()));

    // CURVA, a tubo fermo: l'Invio aspetta il Run.
    const QString zNew = QStringLiteral("-sin(3*u)/2");
    ui->lineTubeZ->setPlainText(zNew);  wait(300);
    pressEnter(ui->lineTubeZ);
    check(eng->tubeZ() == def.z, QStringLiteral("curva modificata, Invio a tubo fermo -> a schermo resta quella di prima"));
    check(ui->btnRunParametric->isEnabled(), QStringLiteral("curva modificata -> Run acceso"));
    applyEquationEdit(ui->lineTubeZ);
    check(eng->tubeZ() == zNew && engineCurve() == fieldCurve(), QStringLiteral("Run -> la curva nuova nel motore"));

    // COSTANTE citata solo dalla curva: bloccata fino al Run, poi in uso.
    ui->lineTubeX->setPlainText(QStringLiteral("A*(sin(u) + 2*sin(2*u))/3"));  wait(300);
    check(!ui->aSlider->isEnabled(), QStringLiteral("A scritta nella curva, prima del Run -> A bloccata"));
    applyEquationEdit(ui->lineTubeX);
    check(ui->aSlider->isEnabled(), QStringLiteral("dopo il Run -> A sbloccata"));
    setConstantByField(QStringLiteral("A"), QStringLiteral("1.3"));
    checkConstants(QStringLiteral("A = 1.3 usata dalla curva del tubo"), QMap<QString, double>{ { QStringLiteral("A"), 1.3 } });

    // CURVA ANIMATA: in moto l'Invio applica al volo.
    ui->lineTubeY->setPlainText(QStringLiteral("(cos(u) - 2*cos(2*u))/3 + 0.2*sin(t)"));  wait(300);
    applyEquationEdit(ui->lineTubeY);
    check(m_mw->isEquationModuleMoving(), QStringLiteral("curva con t, Run -> la geometria si anima"));
    const QString yMoving = QStringLiteral("(cos(u) - 2*cos(2*u))/3 + 0.3*sin(t)");
    ui->lineTubeY->setPlainText(yMoving);  wait(300);
    pressEnter(ui->lineTubeY);
    check(eng->tubeY() == yMoving, QStringLiteral("in moto, Invio sulla curva -> applicata al volo"));

    // SAVE E RIAPERTURA (Save Record: la stessa cattura del Save Surface).
    const LibraryItem saved = captureSave();
    check(saved.isTube && saved.tubeX == m_mw->m_scene.tube.x && saved.tubeY == yMoving
              && saved.tubeZ == zNew && saved.tubeThickness == QLatin1String("1"),
          QStringLiteral("Save -> scrive la curva e lo spessore del tubo"));
    check(saved.x.isEmpty() && saved.y.isEmpty() && saved.z.isEmpty() && !saved.isScript,
          QStringLiteral("Save di un tubo -> equazioni di Surface vuote, non uno script"));
    clickSubTab(0);   // si esce dal tubo, poi lo si riapre dal Save
    m_mw->applyMotionExample(saved);  wait(1500);
    check(m_mw->tubesShown() && ui->subTabParametric->currentWidget() == ui->subTabParametricTubes
              && fieldCurve() == QStringList({ saved.tubeX, saved.tubeY, saved.tubeZ, saved.tubeP })
              && engineCurve() == fieldCurve() && radiusIs(1.0),
          QStringLiteral("record tubo riaperto -> linguetta Tubes, curva e spessore com'erano"));
    checkConstants(QStringLiteral("record tubo riaperto"), QMap<QString, double>{ { QStringLiteral("A"), 1.3 } });
    if (m_mw->isEquationModuleMoving()) { ui->btnRunParametric->click();  wait(400); }

    // TUBI DA SCRIPT: sul sotto-tab Tubes lo script del dock descrive la
    // CURVA (vec4(x, y, z, p)); le sezioni //MESH_BEGIN dichiarano i tubi
    // (u:, thickness:) e `mesh` li distingue. Tre cerchi in piani ruotati
    // attorno a x: il secondo spesso la meta', il terzo mezzo cerchio (aperto).
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Tubi da script: piu' tubi, una mesh ciascuno =="));
    clickSubTab(0);
    clickSubTab(1);   // Tubes da capo: il trifoglio di default
    const QString kTrio = QStringLiteral(
        "//MESH_BEGIN\nu: 0, TAU\n//MESH_END\n"
        "//MESH_BEGIN\nu: 0, TAU\nthickness: 0.5\n//MESH_END\n"
        "//MESH_BEGIN\nu: 0, PI\n//MESH_END\n"
        "float a = mesh * 2.0943951;\n"
        "return vec4(cos(u), sin(u)*cos(a), sin(u)*sin(a), 0.0);\n");
    // Il piano di ogni cerchio: la direzione della sezione e' la sua normale
    // (per una curva piana e' ortogonale a ogni tangente).
    const QVector3D planeNormal[3] = { QVector3D(0.0f, 0.0f, 1.0f),
                                       QVector3D(0.0f, -0.8660254f, -0.5f),
                                       QVector3D(0.0f, 0.8660254f, -0.5f) };
    auto trioOnScreen = [&](const QString &step) {
        const auto &parts = eng->getMeshParts();
        const auto &copies = eng->tubeCopies();
        QStringList bad;
        if (!eng->isTubeModeActive() || !eng->isTubeFromScript()) bad << QStringLiteral("motore non in tubo da script");
        if (parts.size() != 3 || copies.size() != 3) {
            bad << QStringLiteral("%1 parti, %2 copie").arg(parts.size()).arg(copies.size());
        } else {
            if (qAbs(parts[2].uMax - 3.14159265f) > 1e-4f || qAbs(parts[0].vMax - 6.2831853f) > 1e-4f)
                bad << QStringLiteral("domini u/v");
            if (parts[1].tubeThickness != 0.5f || parts[0].tubeThickness >= 0.0f)
                bad << QStringLiteral("spessori %1/%2").arg(parts[0].tubeThickness).arg(parts[1].tubeThickness);
            if (!copies[0].uClosed || !copies[1].uClosed || copies[2].uClosed)
                bad << QStringLiteral("chiusure %1 %2 %3").arg(copies[0].uClosed).arg(copies[1].uClosed).arg(copies[2].uClosed);
            for (int k = 0; k < 3; ++k)
                if (qAbs(QVector3D::dotProduct(copies[k].reference, planeNormal[k])) < 0.99f)
                    bad << QStringLiteral("tubo %1: direzione (%2, %3, %4) fuori dalla normale del piano").arg(k + 1)
                               .arg(copies[k].reference.x(), 0, 'f', 3).arg(copies[k].reference.y(), 0, 'f', 3)
                               .arg(copies[k].reference.z(), 0, 'f', 3);
        }
        check(bad.isEmpty(), step + QStringLiteral(" -> tre tubi, direzioni dalla GPU, chiusure e spessori")
                                 + (bad.isEmpty() ? QString() : QStringLiteral(": ") + bad.join(QStringLiteral("; "))));
    };
    setScriptMode(MainWindow::ScriptModeSurface);
    ui->txtScriptEditor->setPlainText(kTrio);  wait(300);
    m_mw->onRunCurrentScript();  wait(1200);
    trioOnScreen(QStringLiteral("script dei tre cerchi eseguito"));
    gl->grabFramebuffer().save(m_outDir + QStringLiteral("/tube-script-trio.png"));
    check(fieldCurve() == QStringList({ QString(), QString(), QString(), QString() })
              && m_mw->m_scene.surfaceScriptApplied == kTrio && !ui->btnRunParametric->isEnabled(),
          QStringLiteral("script del tubo eseguito -> campi della curva vuoti, Run delle equazioni spento"));
    const LibraryItem savedTrio = captureSave();
    check(savedTrio.isTube && savedTrio.isScript && savedTrio.scriptCode == kTrio
              && savedTrio.tubeX.isEmpty() && savedTrio.x.isEmpty(),
          QStringLiteral("Save di un tubo da script -> tubo, script, curva vuota"));
    clickSubTab(0);   // si esce dal tubo, poi lo si riapre dal Save
    m_mw->applyMotionExample(savedTrio);  wait(1500);
    trioOnScreen(QStringLiteral("record riaperto"));
    check(m_mw->tubesShown() && ui->uMinEdit->isEnabled(),
          QStringLiteral("record riaperto -> linguetta Tubes, limiti u accesi (Tubes %1, u %2 '%3'..'%4', da script %5)")
              .arg(onOff(m_mw->tubesShown()), onOff(ui->uMinEdit->isEnabled()), ui->uMinEdit->text(),
                   ui->uMaxEdit->text(), onOff(m_mw->tubeSceneFromScript())));
    // Il master Start riprende lo script (runScene -> runSceneTubeScript).
    m_mw->performMasterStop();  wait(200);
    m_mw->runScene(MainWindow::RunOrigin::Program);  wait(1200);
    trioOnScreen(QStringLiteral("Run del programma sulla scena da script"));

    // I preset della libreria: un tubo per sezione, tutti chiusi (cerchi e
    // trefoli), col colore proprio di ogni tubo.
    struct TubePreset { const char *rel; int tubes; const char *png; };
    for (const TubePreset &tp : { TubePreset{ "surfaces/Parametric/Solid Curves/Multi Curves/Villarceau Circles.json", 12, "tube-script-villarceau.png" },
                                  TubePreset{ "surfaces/Parametric/Solid Curves/Multi Curves/Trefoil Trio.json", 3, "tube-script-trefoil-trio.png" } }) {
        if (!loadSurface(QString::fromLatin1(tp.rel))) continue;
        const auto &copies = eng->tubeCopies();
        const bool allClosed = std::all_of(copies.begin(), copies.end(),
                                           [](const SurfaceEngine::TubeCopy &c) { return c.uClosed; });
        check(m_mw->tubesShown() && eng->isTubeFromScript() && gl->meshPartCount() == tp.tubes
                  && int(copies.size()) == tp.tubes && allClosed,
              QStringLiteral("%1 -> %2 tubi da script, tutti chiusi (%3 parti, %4 copie)")
                  .arg(QFileInfo(QString::fromLatin1(tp.rel)).baseName()).arg(tp.tubes)
                  .arg(gl->meshPartCount()).arg(copies.size()));
        // Piu' sezioni: il campo Meshes mostra il loro numero ed e' spento.
        check(ui->lineMeshCount->text() == QString::number(tp.tubes) && !ui->lineMeshCount->isEnabled()
                  && !ui->meshCountSlider->isEnabled(),
              QStringLiteral("%1 -> campo Meshes spento su %2 (campo '%3' %4, slider %5)")
                  .arg(QFileInfo(QString::fromLatin1(tp.rel)).baseName()).arg(tp.tubes)
                  .arg(ui->lineMeshCount->text(), onOff(ui->lineMeshCount->isEnabled()),
                       onOff(ui->meshCountSlider->isEnabled())));
        gl->grabFramebuffer().save(m_outDir + QLatin1Char('/') + QString::fromLatin1(tp.png));
    }

    // Stessa regola aprendo un RECORD e una superficie multi-mesh da script.
    for (const char *rel : { "records/Rotations/Parametric/Solid Curves/Multi Curves/Borromean Rings Spinning.json",
                             "surfaces/Parametric/Surfaces/Multi Meshes/S3/Hopf Tori.json" }) {
        const QString path = QString::fromLatin1(rel);
        if (!(path.startsWith(QLatin1String("records/")) ? loadRecord(path) : loadSurface(path))) continue;
        check(ui->lineMeshCount->text() == QString::number(gl->meshPartCount()) && !ui->lineMeshCount->isEnabled()
                  && !ui->meshCountSlider->isEnabled(),
              QStringLiteral("%1 -> campo Meshes spento sulle sezioni (%2 parti, campo '%3' %4, slider %5)")
                  .arg(QFileInfo(path).baseName()).arg(gl->meshPartCount())
                  .arg(ui->lineMeshCount->text(), onOff(ui->lineMeshCount->isEnabled()),
                       onOff(ui->meshCountSlider->isEnabled())));
        m_mw->performMasterStop();
    }

    // Una sezione sola: il campo Meshes comanda le copie. Lissajous Layers
    // Wave parte con gli strati del file; a 8 l'ottavo prende il suo colore
    // dal file.
    {
        const QString kWave = QStringLiteral("records/Animations/Parametric/Solid Curves/Multi Curves/Lissajous Layers Wave.json");
        LibraryManager lm;
        const LibraryItem file = lm.parseJson(m_root + QLatin1Char('/') + kWave, LibraryType::Motion);
        const int layers = file.meshCount.toInt();
        if (loadRecord(kWave) && file.meshParts.size() >= 8 && layers >= 1 && layers != 8) {
            check(gl->meshPartCount() == layers && ui->lineMeshCount->text() == QString::number(layers)
                      && ui->lineMeshCount->isEnabled() && ui->meshCountSlider->isEnabled(),
                  QStringLiteral("Lissajous Layers Wave -> %1 strati dal campo Meshes, acceso (%2 parti, campo '%3' %4, slider %5)")
                      .arg(layers).arg(gl->meshPartCount()).arg(ui->lineMeshCount->text(), onOff(ui->lineMeshCount->isEnabled()),
                                                                onOff(ui->meshCountSlider->isEnabled())));
            const float t0 = gl->clockTimes().geom;
            ui->meshCountSlider->setValue(8);  wait(800);
            const MeshPart &p7 = eng->getMeshParts().back();
            const MeshPart &f7 = file.meshParts[7];
            check(gl->meshPartCount() == 8 && qAbs(p7.colorR - f7.colorR) < 1e-4f
                      && qAbs(p7.colorG - f7.colorG) < 1e-4f && qAbs(p7.colorB - f7.colorB) < 1e-4f,
                  QStringLiteral("Meshes a 8 -> otto strati, l'ottavo col suo colore del file (%1 parti)")
                      .arg(gl->meshPartCount()));
            // Lo slider e' un commit di servizio: l'animazione non si ferma
            // (si fermava) e non riparte da capo.
            const float t1 = gl->clockTimes().geom;
            wait(400);
            const float t2 = gl->clockTimes().geom;
            check(gl->isSurfaceAnimating() && t1 > t0 && t2 > t1 && m_mw->m_btnStart->text() == QLatin1String("STOP"),
                  QStringLiteral("Meshes a 8 con la fase in moto -> l'animazione prosegue (t %1 -> %2 -> %3, master %4)")
                      .arg(t0, 0, 'f', 2).arg(t1, 0, 'f', 2).arg(t2, 0, 'f', 2).arg(masterState()));
            gl->grabFramebuffer().save(m_outDir + QStringLiteral("/lissajous-layers-8.png"));
            ui->meshCountSlider->setValue(layers);  wait(800);
            m_mw->performMasterStop();
        }
    }

    // LA COSTANTE E NEI CAMPI VALUTATI DA EXPRTK (Meshes, limiti; 2026-11-07).
    // ExprTk non distingue maiuscole: la 'e' di Nepero, registrata prima,
    // oscurava la E dello slider, che valeva 2.71828 a qualunque valore
    // (parseUIConstant, substituteConstantE). La 'e' minuscola resta Nepero e
    // la notazione scientifica (2E1) non va toccata.
    {
        bool okE = false, okLower = false, okSci = false;
        const float vE = m_mw->parseUIConstant(QStringLiteral("3*round(D) + 6*sgn(round(E))"), 1, 1, 1, 6, 0, 1, 0, &okE);
        const float vLower = m_mw->parseUIConstant(QStringLiteral("e"), 1, 1, 1, 1, 5, 1, 0, &okLower);
        const float vSci = m_mw->parseUIConstant(QStringLiteral("2E1 + E"), 1, 1, 1, 1, 5, 1, 0, &okSci);
        check(okE && vE == 18.0f && okLower && qAbs(vLower - 2.7182818f) < 1e-5f && okSci && vSci == 25.0f,
              QStringLiteral("costanti nei campi: 3*round(D) + 6*sgn(round(E)) con D = 6, E = 0 -> %1 (18); "
                             "e -> %2 (Nepero); 2E1 + E con E = 5 -> %3 (25)")
                  .arg(vE).arg(vLower, 0, 'f', 5).arg(vSci));
        // UNA COSTANTE CITATA SOLO DAL CAMPO MESHES e' in uso (il campo e' fra
        // le fonti delle costanti, tubeConstantSource): Spherical Spirals ha
        // Meshes = A ("Slider A: how many spirals") e A in nessuna equazione.
        const QString kSpirals = QStringLiteral("surfaces/Parametric/Solid Curves/Multi Curves/Spherical Spirals.json");
        if (loadSurface(kSpirals)) {
            const bool openOn = ui->aSlider->isEnabled();
            const int openParts = gl->meshPartCount();
            setConstantBySlider(QStringLiteral("A"), 4.0);
            wait(600);
            check(openOn && openParts == 6 && ui->aSlider->isEnabled() && gl->meshPartCount() == 4,
                  QStringLiteral("Spherical Spirals (Meshes = A): aperto con %1 spirali, slider A %2; "
                                 "A = 4 dallo slider -> %3 spirali, slider A %4")
                      .arg(openParts).arg(onOff(openOn)).arg(gl->meshPartCount()).arg(onOff(ui->aSlider->isEnabled())));
        }
        // Meshes = E: prima il campo, che rende E "in uso" (lo script del
        // record non la cita), poi il valore di E.
        const QString kWaveE = QStringLiteral("records/Animations/Parametric/Solid Curves/Multi Curves/Lissajous Layers Wave.json");
        if (loadRecord(kWaveE)) {
            typeInField(ui->lineMeshCount, QStringLiteral("E"));
            pressEnter(ui->lineMeshCount);
            wait(800);
            setConstantByField(QStringLiteral("E"), QStringLiteral("5"));
            wait(400);
            check(gl->meshPartCount() == 5 && ui->eSlider->isEnabled(),
                  QStringLiteral("Meshes = E, poi E = 5 -> %1 strati (5), slider E %2")
                      .arg(gl->meshPartCount()).arg(onOff(ui->eSlider->isEnabled())));
            m_mw->performMasterStop();
            m_discardOnPrompt = true;
            loadRecord(kWaveE);   // di nuovo il record com'e' nel file
            m_discardOnPrompt = false;
        }
    }

    // MASTER coi tubi da SCRIPT animati da t: la geometria e' un modulo (prima
    // non lo era: con la geometria ferma il master restava su STOP).
    if (loadRecord(QStringLiteral("records/Animations/Parametric/Solid Curves/Multi Curves/Lissajous Layers Wave.json"))) {
        const MainWindow::MasterActivity a = m_mw->masterActivity();
        check(a.eqAvailable && a.eqRunning && m_mw->m_btnStart->text() == QLatin1String("STOP"),
              QStringLiteral("tubi da script con t -> la geometria e' un modulo in moto, master STOP (%1)").arg(masterState()));
        // Il tubo si comanda dal dock Script: quello delle equazioni resta
        // spento, come per ogni superficie da script (prima diceva "Stop").
        check(!ui->btnRunParametric->isEnabled() && ui->btnRunParametric->text() == QLatin1String("Run"),
              QStringLiteral("tubi da script in moto -> Run del dock Equations spento ('%1', %2)")
                  .arg(ui->btnRunParametric->text(), onOff(ui->btnRunParametric->isEnabled())));
        setScriptMode(MainWindow::ScriptModeSurface);
        ui->btnRunCurrentScript->click();  wait(300);   // Stop Tubes
        check(!m_mw->masterActivity().eqRunning && m_mw->m_btnStart->text() == QLatin1String("START"),
              QStringLiteral("Stop dal dock Script -> geometria ferma, master START (%1)").arg(masterState()));
        check(!ui->btnRunParametric->isEnabled(),
              QStringLiteral("tubi da script fermi -> Run del dock Equations ancora spento"));
        m_mw->m_btnStart->click();  wait(300);
        check(m_mw->masterActivity().eqRunning && m_mw->m_btnStart->text() == QLatin1String("STOP"),
              QStringLiteral("master START -> i tubi ripartono (%1)").arg(masterState()));
        m_mw->performMasterStop();
    }

    // TEXTURE su un tubo con costanti INTERE (discreteConstants): la curva
    // resta quella del file (prima A e B tornavano a 1 e il nodo diventava un
    // anello).
    if (loadRecord(QStringLiteral("records/Rotations/Parametric/Solid Curves/Single Curves/Clifford Knot Rotating.json"))) {
        const QString before = QStringLiteral("A=%1 B=%2").arg(ui->lineA->text(), ui->lineB->text());
        selectTexture(QStringLiteral("textures/Procedurals/Plasma.json"));
        const QString after = QStringLiteral("A=%1 B=%2").arg(ui->lineA->text(), ui->lineB->text());
        const QVector4D mp = gl->getConstantsMap().isEmpty() ? QVector4D()
                             : QVector4D(gl->getConstantsMap().value(QStringLiteral("A")),
                                         gl->getConstantsMap().value(QStringLiteral("B")), 0, 0);
        check(before == QLatin1String("A=2 B=3") && after == before && qFuzzyCompare(mp.x(), 2.0f)
                  && qFuzzyCompare(mp.y(), 3.0f),
              QStringLiteral("texture su Clifford Knot Rotating -> costanti intatte (prima %1, dopo %2, motore A=%3 B=%4)")
                  .arg(before, after).arg(mp.x()).arg(mp.y()));
        // Clic accanto alla maniglia su una costante DISCRETA: un intero, e
        // il valore resta intero (prima 2 -> 2.1, lo snap era solo al rilascio).
        ui->aSlider->triggerAction(QAbstractSlider::SliderPageStepAdd);  wait(400);
        const QString up = ui->lineA->text();
        ui->aSlider->triggerAction(QAbstractSlider::SliderSingleStepSub);  wait(400);
        const QString down = ui->lineA->text();
        // C e' continua: il clic sposta di 0.1, come sempre.
        const QString c0 = ui->lineC->text();
        ui->cSlider->triggerAction(QAbstractSlider::SliderPageStepAdd);  wait(400);
        check(up == QLatin1String("3") && down == QLatin1String("2") && ui->aSlider->value() == 200
                  && c0 == QLatin1String("1") && ui->lineC->text() == QLatin1String("1.1"),
              QStringLiteral("clic accanto alla maniglia -> A discreta 2 -> %1 -> %2 (slider %3), C continua %4 -> %5")
                  .arg(up, down).arg(ui->aSlider->value()).arg(c0, ui->lineC->text()));
        m_mw->performMasterStop();
    }

    // LUCE 4D sui tubi (dock 4D): Directional e Observer danno risultati
    // diversi fra loro e dalla luce normale (il tubo costruito nella scena
    // usa il suo piano tangente 4D, tubeLight4D).
    if (loadSurface(QStringLiteral("surfaces/Parametric/Solid Curves/Single Curves/S3/Clifford Torus Knot.json"))) {
        auto changedPct = [](const QImage &a0, const QImage &b0) {
            const QImage a = a0.convertToFormat(QImage::Format_RGB32), b = b0.convertToFormat(QImage::Format_RGB32);
            if (a.size() != b.size() || a.isNull()) return 100.0;
            qint64 diff = 0;
            for (int y = 0; y < a.height(); ++y) {
                const QRgb *pa = reinterpret_cast<const QRgb *>(a.constScanLine(y));
                const QRgb *pb = reinterpret_cast<const QRgb *>(b.constScanLine(y));
                for (int x = 0; x < a.width(); ++x)
                    if (qAbs(qGray(pa[x]) - qGray(pb[x])) > 6) ++diff;
            }
            return 100.0 * double(diff) / double(a.width() * a.height());
        };
        gl->set4DLighting(false);  wait(250);
        const QImage plain = gl->grabFramebuffer();
        gl->set4DLighting(true);
        gl->setLightingMode4D(0);  wait(250);
        const QImage directional = gl->grabFramebuffer();
        gl->setLightingMode4D(1);  wait(250);
        const QImage observer = gl->grabFramebuffer();
        directional.save(m_outDir + QStringLiteral("/tube-light4d-directional.png"));
        observer.save(m_outDir + QStringLiteral("/tube-light4d-observer.png"));
        plain.save(m_outDir + QStringLiteral("/tube-light4d-off.png"));
        const double dOff = changedPct(plain, directional), dObs = changedPct(directional, observer);
        check(dOff > 1.0 && dObs > 1.0,
              QStringLiteral("luce 4D sul tubo -> Directional diversa dalla normale (%1%), Observer da Directional (%2%)")
                  .arg(dOff, 0, 'f', 2).arg(dObs, 0, 'f', 2));
        gl->set4DLighting(false);
        gl->setLightingMode4D(0);
    }

    // MASTER con le texture animate di piu' fasce: ogni fascia e' un orologio.
    // Fermata una sola fascia (le altre in moto) c'e' qualcosa di spento: START.
    if (loadSurface(QStringLiteral("surfaces/Parametric/Solid Curves/Multi Curves/Trefoil Trio.json"))) {
        if (!ui->radioMeshOne->isChecked()) { ui->radioMeshOne->click();  wait(200); }
        for (int k : { 1, 2 }) {
            ui->spinMeshSel->setValue(k);  wait(300);
            selectTexture(QStringLiteral("textures/Procedurals/Wavy Gradient.json"));
        }
        const auto &parts = eng->getMeshParts();
        check(parts.size() == 3 && parts[0].texAnimating && parts[1].texAnimating
                  && m_mw->m_btnStart->text() == QLatin1String("STOP"),
              QStringLiteral("texture animate sulle fasce 1 e 2 -> in moto, master STOP (%1)").arg(masterState()));
        setScriptMode(MainWindow::ScriptModeTexture);
        ui->btnRunCurrentScript->click();  wait(300);   // Stop della sola fascia 2
        check(eng->getMeshParts()[0].texAnimating && !eng->getMeshParts()[1].texAnimating
                  && m_mw->m_btnStart->text() == QLatin1String("START"),
              QStringLiteral("Stop della texture della fascia 2 -> la fascia 1 gira ancora, master START (%1)").arg(masterState()));
        m_mw->m_btnStart->click();  wait(300);
        check(eng->getMeshParts()[0].texAnimating && eng->getMeshParts()[1].texAnimating
                  && m_mw->m_btnStart->text() == QLatin1String("STOP"),
              QStringLiteral("master START -> riparte anche la fascia 2 (%1)").arg(masterState()));
        m_mw->performMasterStop();
        setScriptMode(MainWindow::ScriptModeSurface);
    }

    // TUTTI I PRESET TUBO della libreria (superfici e record): si aprono sul
    // sotto-tab Tubes senza popup, il tubo e' quello del file (equazioni o
    // script), gli slider delle costanti che la curva usa sono accesi.
    // Un'immagine per preset nel report, da guardare.
    {
        const QStringList rels = presetsWhere([](const LibraryItem &item, bool) {
            return item.isTube && !item.isImplicitMode;
        });
        check(!rels.isEmpty(), QStringLiteral("la libreria ha preset tubo (%1)").arg(rels.size()));
        QDir().mkpath(m_outDir + QStringLiteral("/tubes"));
        for (const QString &rel : rels) {
            const int popups = m_popupsClosed;
            const bool isRecord = rel.startsWith(QLatin1String("records/"));
            if (!(isRecord ? loadRecord(rel) : loadSurface(rel))) continue;
            wait(500);
            LibraryManager lm;
            const LibraryItem item = lm.parseJson(m_root + QLatin1Char('/') + rel,
                                                  isRecord ? LibraryType::Motion : LibraryType::Surface);
            const bool fromScript = !item.scriptCode.trimmed().isEmpty();
            QStringList bad;
            if (m_popupsClosed != popups) bad << QStringLiteral("popup al caricamento");
            if (!m_mw->tubesShown() || !eng->isTubeModeActive()) bad << QStringLiteral("non e' un tubo a schermo");
            if (eng->isTubeFromScript() != fromScript) bad << QStringLiteral("script %1 nel motore").arg(onOff(eng->isTubeFromScript()));
            if (!fromScript && engineCurve() != QStringList({ item.tubeX, item.tubeY, item.tubeZ, item.tubeP }))
                bad << QStringLiteral("curva nel motore diversa dal file");
            QString curveText = fromScript ? item.scriptCode
                                           : item.tubeX + " " + item.tubeY + " " + item.tubeZ + " " + item.tubeP;
            curveText.remove(QRegularExpression(QStringLiteral("//[^\\n]*")));   // i commenti non usano costanti
            const QList<QPair<QString, QSlider *>> sliders = {
                { QStringLiteral("A"), ui->aSlider }, { QStringLiteral("B"), ui->bSlider },
                { QStringLiteral("C"), ui->cSlider }, { QStringLiteral("D"), ui->dSlider } };
            for (const auto &ls : sliders) {
                if (!curveText.contains(QRegularExpression(QStringLiteral("\\b%1\\b").arg(ls.first)))) continue;
                if (!ls.second->isEnabled()) bad << QStringLiteral("slider %1 spento").arg(ls.first);
            }
            check(bad.isEmpty(), QStringLiteral("%1 -> tubo %2%3").arg(rel, fromScript ? QStringLiteral("da script") : QStringLiteral("da equazioni"),
                                                                      bad.isEmpty() ? QString() : QStringLiteral(": ") + bad.join(QStringLiteral("; "))));
            QString png = rel;
            png.replace(QLatin1Char('/'), QLatin1Char('_')).replace(QStringLiteral(".json"), QStringLiteral(".png"));
            gl->grabFramebuffer().save(m_outDir + QStringLiteral("/tubes/") + png);
            if (m_mw->isEquationModuleMoving()) m_mw->performMasterStop();
        }
    }

    // SEZIONE TRASPORTATA: con la rotazione 4D la sezione orientata punto per
    // punto si strozzava in qualche posa (pizzicature). Con il compute la
    // passata deve girare; un provino di 16 pose con e senza, da guardare.
    if (loadRecord(QStringLiteral("records/Rotations/Parametric/Solid Curves/Single Curves/Clifford Knot Rotating.json"))) {
        if (m_mw->isAnythingMoving()) m_mw->performMasterStop();
        const bool compute = gl->rhi() && gl->rhi()->isFeatureSupported(QRhi::Compute);
        check(!compute || gl->tubeFramesActive(),
              QStringLiteral("tubo 4D -> sezione trasportata dalla passata compute (compute %1, passata %2)")
                  .arg(onOff(compute), onOff(gl->tubeFramesActive())));
        // Le pose a piena risoluzione in tube-frames/<modo>/, per il confronto
        // (la geometria e' la stessa: cambia solo dove gli anelli si strozzano).
        auto contactSheet = [&](const QString &mode) {
            const QSize cell(300, 190);
            QImage sheet(cell.width() * 4, cell.height() * 4, QImage::Format_RGB32);
            sheet.fill(Qt::black);
            QPainter painter(&sheet);
            const QString dir = m_outDir + QStringLiteral("/tube-frames/") + mode;
            QDir().mkpath(dir);
            for (int k = 0; k < 48; ++k) {
                gl->setRotation4D(0.13f * k, 0.09f * k, 0.1f);
                wait(120);
                const QImage shot = gl->grabFramebuffer();
                shot.save(dir + QStringLiteral("/%1.png").arg(k, 2, 10, QLatin1Char('0')));
                if (k % 3 == 0 && k / 3 < 16)
                    painter.drawImage(((k / 3) % 4) * cell.width(), ((k / 3) / 4) * cell.height(),
                                      shot.scaled(cell, Qt::KeepAspectRatio, Qt::SmoothTransformation));
            }
            painter.end();
            sheet.save(m_outDir + QStringLiteral("/tube-frames-") + mode + QStringLiteral(".png"));
        };
        contactSheet(QStringLiteral("transported"));
        gl->releaseTubeFramePipeline();
        gl->update();
        contactSheet(QStringLiteral("local"));
        gl->rebuildShader();
        wait(300);
    }

    // ANELLI DOVE SERVONO: mentre la fase corre, le figure di Lissajous Layers
    // Wave passano vicino a cuspidi; con gli anelli uniformi in u la punta si
    // chiudeva piatta, con una tacca. Pose a tempi fissi (gli orologi li avanza
    // il test, come il recorder), con la passata e senza, in tube-cusps/<modo>/.
    if (loadRecord(QStringLiteral("records/Animations/Parametric/Solid Curves/Multi Curves/Lissajous Layers Wave.json"))) {
        const bool compute = gl->rhi() && gl->rhi()->isFeatureSupported(QRhi::Compute);
        // La passata nasce col primo fotogramma, che in 4K a volte arriva dopo
        // l'attesa del load: la verifica falliva, e le immagini subito dopo
        // l'avevano gia' (17 e 22 dicembre 2026). Al piu' 5 s.
        for (int i = 0; i < 50 && compute && !gl->tubeFramesActive(); ++i) wait(100);
        check(!compute || gl->tubeFramesActive(),
              QStringLiteral("Lissajous Layers Wave -> anelli distribuiti dalla passata compute (compute %1, passata %2)")
                  .arg(onOff(compute), onOff(gl->tubeFramesActive())));
        auto poses = [&](const QString &mode) {
            const QString dir = m_outDir + QStringLiteral("/tube-cusps/") + mode;
            QDir().mkpath(dir);
            gl->setClocksDrivenByRecorder(true);
            gl->resetTime();
            for (int k = 0; k < 32; ++k) {
                gl->advanceClocksBy(0.25f);
                wait(120);
                gl->grabFramebuffer().save(dir + QStringLiteral("/%1.png").arg(k, 2, 10, QLatin1Char('0')));
            }
            gl->setClocksDrivenByRecorder(false);
        };
        poses(QStringLiteral("adaptive"));
        gl->releaseTubeFramePipeline();
        gl->update();
        poses(QStringLiteral("uniform"));
        gl->rebuildShader();
        wait(300);
        if (m_mw->isAnythingMoving()) m_mw->performMasterStop();
    }

    // BORDO SU UN TUBO APERTO: cade sugli anelli estremi, che la passata
    // lascia agli estremi del dominio. Compila la variante bordo + tubo.
    if (loadSurface(QStringLiteral("surfaces/Parametric/Solid Curves/Single Curves/Open Helix.json"))) {
        const QImage before = gl->grabFramebuffer();
        gl->setBorderRadius(0.03f);  wait(600);
        const QImage after = gl->grabFramebuffer();
        after.save(m_outDir + QStringLiteral("/tube-border.png"));
        check(before != after && gl->tubeFramesActive(),
              QStringLiteral("Open Helix col bordo -> bordo agli estremi del tubo, passata attiva (%1)")
                  .arg(onOff(gl->tubeFramesActive())));
        gl->setBorderRadius(0.0f);  wait(300);
    }

    // UN TUBO, POI UN RECORD GEODETICO (segnalato: la superficie spariva). Le
    // equazioni geodetiche (x = U, ...) non compilano come parametriche, e il
    // tentativo fallito rimetteva il tubo nel motore: lo shader disegnava la
    // curva al posto della mesh del flusso.
    {
        const QString kKnot = QStringLiteral("records/Rotations/Parametric/Solid Curves/Single Curves/Clifford Knot Rotating.json");
        const QString kGeo  = QStringLiteral("records/Animations/Parametric/Surfaces/Geodesic Flows/Breathing Hyperboloid.json");
        if (loadRecord(kKnot) && eng->isTubeModeActive() && loadRecord(kGeo)) {
            wait(800);
            check(gl->isCustomMesh() && !eng->isTubeModeActive() && !m_mw->tubesShown(),
                  QStringLiteral("Clifford Knot Rotating, poi Breathing Hyperboloid -> mesh del flusso, "
                                 "niente tubo nel motore (custom %1, tubo %2)")
                      .arg(onOff(gl->isCustomMesh()), onOff(eng->isTubeModeActive())));
            gl->grabFramebuffer().save(m_outDir + QStringLiteral("/tube-then-geodesic.png"));
            if (m_mw->isAnythingMoving()) m_mw->performMasterStop();
        }
        // Il giro riparte dalla linguetta Tubes.
        ui->tabModeSelector->setCurrentIndex(0);  wait(1500);
        clickSubTab(1);
    }

    // RITORNO A SURFACE: la superficie di default, i limiti v/w di nuovo.
    clickSubTab(0);
    check(!m_mw->tubesShown() && !eng->isTubeModeActive() && !ui->vMinEdit->isHidden()
              && ui->panelTubeThickness->isHidden(),
          QStringLiteral("ritorno a Surface -> superficie di default, limiti v/w visibili, niente Thickness"));
    m_discardOnPrompt = false;
}

bool ScenarioTest::loadRecord(const QString &rel)
{
    LibraryManager lm;
    const QString path = m_root + QLatin1Char('/') + rel;
    const LibraryItem item = lm.parseJson(path, LibraryType::Motion);
    // parseJson da' il nome del file anche a un file che non c'e': senza il
    // controllo il test proseguiva su una scena vuota (records/DMI tolta
    // dalla libreria, 29 novembre 2026: una foto tutta sfondo, non un errore).
    if (!QFileInfo::exists(path) || item.name.isEmpty()) {
        check(false, QStringLiteral("record non trovato o non caricabile: ") + rel);
        return false;
    }
    m_record = QFileInfo(rel).baseName();
    for (int attempt = 0; attempt < 3; ++attempt) {
        m_watchdogFired = false;
        m_mw->applyMotionExample(item);
        if (m_mw->m_audioController) m_mw->m_audioController->stopAll();
        wait(1500);
        if (!m_watchdogFired) break;
        m_lines.append(QStringLiteral("        (watchdog della GPU durante il load: record ricaricato)"));
        wait(1500);
    }
    return true;
}

QStringList ScenarioTest::presetsWhere(const std::function<bool(const LibraryItem &, bool isRecord)> &pick) const
{
    QStringList rels;
    LibraryManager lm;
    for (const char *dir : { "surfaces", "records" }) {
        const bool isRecord = (qstrcmp(dir, "records") == 0);
        QDirIterator it(m_root + QLatin1Char('/') + QString::fromLatin1(dir), { QStringLiteral("*.json") },
                        QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString path = it.next();
            const LibraryItem item = lm.parseJson(path, isRecord ? LibraryType::Motion : LibraryType::Surface);
            if (!item.name.isEmpty() && pick(item, isRecord)) rels << QDir(m_root).relativeFilePath(path);
        }
    }
    rels.sort();
    return rels;
}

bool ScenarioTest::loadSurface(const QString &rel)
{
    LibraryManager lm;
    const QString path = m_root + QLatin1Char('/') + rel;
    const LibraryItem item = lm.parseJson(path, LibraryType::Surface);
    if (!QFileInfo::exists(path) || item.name.isEmpty()) {   // vedi loadRecord
        check(false, QStringLiteral("superficie non trovata o non caricabile: ") + rel);
        return false;
    }
    m_mw->applySurfaceExample(item);
    if (m_mw->m_audioController) m_mw->m_audioController->stopAll();
    wait(1200);
    return true;
}

bool ScenarioTest::selectTexture(const QString &rel)
{
    const QList<LibraryItem> &list = m_mw->m_libraryManager.m_textures;
    for (int i = 0; i < list.size(); ++i) {
        if (!QDir::fromNativeSeparators(list.at(i).filePath).endsWith(rel)) continue;
        // Il click VERO sulla voce dell'albero (onExampleItemClicked, che guarda
        // sender()): conferma del lavoro non salvato, ramo del riclic sulla
        // texture gia' attiva, e solo poi handleTextureSelection. Chiamando
        // quest'ultima direttamente il test provava un percorso che il click
        // non fa (il riclic, per esempio, non ci arriva).
        QTreeWidget *tree = m_mw->ui->treeTextures;
        for (QTreeWidgetItemIterator it(tree); *it; ++it) {
            const QVariant v = (*it)->data(0, Qt::UserRole + 1);
            if (!v.isValid() || v.toInt() != i || (*it)->childCount() > 0) continue;
            m_discardOnPrompt = true;
            tree->setCurrentItem(*it);
            emit tree->itemClicked(*it, 0);
            wait(600);
            m_discardOnPrompt = false;
            return true;
        }
        check(false, QStringLiteral("texture senza voce nell'albero della Library: ") + rel);
        return false;
    }
    check(false, QStringLiteral("texture non trovata nella libreria dell'app: ") + rel);
    return false;
}

void ScenarioTest::checkTextureEnabled(const QString &step, bool expectedIntent)
{
    GLWidget *gl = m_mw->ui->glWidget;
    const bool intent  = m_mw->m_scene.surfaceTextureState;
    const bool wire    = (m_mw->m_scene.renderMode == 2);
    const bool onBg    = m_mw->editingBackground();
    // AMBITO MESH (fascia selezionata su una multi-mesh): il wireframe globale
    // non spegne la texture globale, e il checkbox mostra la FASCIA -- il suo
    // stato efficace (MeshPart::effectiveTextureEnabledMulti) -- non l'intenzione.
    const int part = gl->activeMeshPart();
    const bool editingOneMesh = part >= 0 && gl->meshPartCount() > 1;
    const bool globalWire = wire && !editingOneMesh;
    const bool engine  = gl->isTextureEnabled();
    const bool chk     = m_mw->ui->chkBoxTexture->isChecked();
    const bool chkOn   = m_mw->ui->chkBoxTexture->isEnabled();

    PresetSerializer::MotionRunState run;
    run.rotating = gl->isAnimating();
    run.path4D   = m_mw->pathRunning(CameraPaths::Path4D);
    run.path3D   = m_mw->pathRunning(CameraPaths::Path3D);
    const bool saved = m_mw->m_presetSerializer
                           ->captureMotionState(m_record, run, true).textureEnabled;

    QStringList bad;
    if (intent != expectedIntent)
        bad << QStringLiteral("intenzione %1, attesa %2").arg(onOff(intent), onOff(expectedIntent));
    if (engine != (intent && !globalWire))
        bad << QStringLiteral("motore %1 (intenzione %2, wireframe %3)")
                   .arg(onOff(engine), onOff(intent), onOff(globalWire));
    if (!onBg && editingOneMesh) {
        // Fascia in wireframe: la sua texture non si disegna, checkbox spento
        // (come la superficie in wireframe in ambito All).
        const auto &parts = gl->getEngine()->getMeshParts();
        const bool partWire = gl->activeMeshEffectiveRenderMode() == 2;
        const bool eff = !partWire && parts[part].effectiveTextureEnabledMulti();
        if (chk != eff)
            bad << QStringLiteral("checkbox %1, fascia %2 %3%4").arg(onOff(chk)).arg(part + 1)
                       .arg(onOff(eff), partWire ? QStringLiteral(" (in wireframe)") : QString());
    } else if (!onBg) {
        if (wire && (chk || chkOn))
            bad << QStringLiteral("checkbox in wireframe: %1, %2")
                       .arg(onOff(chk), chkOn ? QStringLiteral("abilitato") : QStringLiteral("disabilitato"));
        if (!wire && (!chkOn || chk != intent))
            bad << QStringLiteral("checkbox %1 (%2), intenzione %3")
                       .arg(onOff(chk), chkOn ? QStringLiteral("abilitato") : QStringLiteral("disabilitato"),
                            onOff(intent));
    }
    if (saved != intent)
        bad << QStringLiteral("il Save scriverebbe %1, intenzione %2").arg(onOff(saved), onOff(intent));
    if (!textureCheckboxProblem().isEmpty()) bad << textureCheckboxProblem();

    check(bad.isEmpty(), QStringLiteral("%1 -> texture %2%3")
                             .arg(step, onOff(intent),
                                  bad.isEmpty() ? QString() : QStringLiteral(": ") + bad.join(QStringLiteral("; "))));
}

void ScenarioTest::setTexColorBySliders(bool slot2, const QColor &c)
{
    Ui::MainWindow *ui = m_mw->ui;
    (slot2 ? ui->radioTexColor2 : ui->radioTexColor1)->click();
    wait(100);
    ui->sliderR->setValue(c.red());
    ui->sliderG->setValue(c.green());
    ui->sliderB->setValue(c.blue());
    wait(200);
}

void ScenarioTest::checkTexColors(const QString &step, const QColor &global1, const QColor &global2,
                                  const QColor &shown1, const QColor &shown2)
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    const QColor g1 = gl->globalTexColor1(), g2 = gl->globalTexColor2();

    // Colori EFFICACI del bersaglio, come li disegna il motore: una fascia con
    // colori propri usa quelli, le altre (e la superficie in ambito All) i due
    // slot globali.
    QColor e1 = g1, e2 = g2;
    const int part = gl->activeMeshPart();
    const auto &parts = gl->getEngine()->getMeshParts();
    if (part >= 0 && part < (int)parts.size() && parts[part].hasCustomTexColors()) {
        const MeshPart &p = parts[part];
        e1 = QColor::fromRgbF(p.texCol1R, p.texCol1G, p.texCol1B);
        e2 = QColor::fromRgbF(p.texCol2R, p.texCol2G, p.texCol2B);
    }
    const QColor s1 = m_mw->surfaceTexColor(1), s2 = m_mw->surfaceTexColor(2);

    PresetSerializer::MotionRunState run;
    run.rotating = gl->isAnimating();
    run.path4D   = m_mw->pathRunning(CameraPaths::Path4D);
    run.path3D   = m_mw->pathRunning(CameraPaths::Path3D);
    const LibraryItem saved = m_mw->m_presetSerializer->captureMotionState(m_record, run, true);

    QStringList bad;
    if (global1.isValid() && (g1.name() != global1.name() || g2.name() != global2.name()))
        bad << QStringLiteral("globali %1 %2, attesi %3 %4")
                   .arg(g1.name(), g2.name(), global1.name(), global2.name());
    const QColor x1 = shown1.isValid() ? shown1 : global1, x2 = shown1.isValid() ? shown2 : global2;
    if (x1.isValid() && (e1.name() != x1.name() || e2.name() != x2.name()))
        bad << QStringLiteral("il motore disegna %1 %2, attesi %3 %4")
                   .arg(e1.name(), e2.name(), x1.name(), x2.name());
    if (!m_mw->editingBackground() && (s1.name() != e1.name() || s2.name() != e2.name()))
        bad << QStringLiteral("picker %1 %2, il motore disegna %3 %4%5")
                   .arg(s1.name(), s2.name(), e1.name(), e2.name(),
                        part >= 0 ? QStringLiteral(" (fascia %1)").arg(part + 1) : QString());
    // Gli slider mostrano lo slot scelto quando editano davvero i colori della
    // texture (stessa condizione di onColorTargetChanged).
    const bool texHere = part >= 0 ? gl->activeMeshTextureActive() : m_mw->m_scene.surfaceTextureState;
    if (!m_mw->editingBackground() && !ui->radioWF->isChecked() && texHere
        && m_mw->activeTextureUsesColors()) {
        const QColor sl(ui->sliderR->value(), ui->sliderG->value(), ui->sliderB->value());
        const QColor want = ui->radioTexColor2->isChecked() ? e2 : e1;
        if (sl.name() != want.name())
            bad << QStringLiteral("slider %1, colore %2 %3").arg(sl.name())
                       .arg(ui->radioTexColor2->isChecked() ? 2 : 1).arg(want.name());
    }
    if (saved.texColor1 != g1.name() || saved.texColor2 != g2.name())
        bad << QStringLiteral("il Save scriverebbe %1 %2, globali %3 %4")
                   .arg(saved.texColor1, saved.texColor2, g1.name(), g2.name());

    check(bad.isEmpty(), QStringLiteral("%1 -> colori %2 %3%4")
                             .arg(step, e1.name(), e2.name(),
                                  bad.isEmpty() ? QString() : QStringLiteral(": ") + bad.join(QStringLiteral("; "))));
}

void ScenarioTest::checkBackground(const QString &step, const QString &expectedImage)
{
    GLWidget *gl = m_mw->ui->glWidget;
    const bool on = gl->isBackgroundTextureEnabled();
    const QString enginePath = gl->backgroundImagePath();
    const bool engineDefault = enginePath.isEmpty() || enginePath == QLatin1String("background.png");
    const QString shown = engineDefault ? QString() : QFileInfo(enginePath).fileName();

    PresetSerializer::MotionRunState run;
    run.rotating = gl->isAnimating();
    run.path4D   = m_mw->pathRunning(CameraPaths::Path4D);
    run.path3D   = m_mw->pathRunning(CameraPaths::Path3D);
    const LibraryItem saved = m_mw->m_presetSerializer->captureMotionState(m_record, run, true);
    static const QRegularExpression imgRe(QStringLiteral(R"(^\s*//IMG:\s*(.*)$)"),
                                          QRegularExpression::MultilineOption);
    const QRegularExpressionMatch m = imgRe.match(saved.bgTextureCode);
    const QString savedImage = m.hasMatch() ? QFileInfo(m.captured(1).trimmed()).fileName() : QString();
    // Lo SCRIPT dello sfondo (editor o slot) dice quale immagine usa.
    const QRegularExpressionMatch ms = imgRe.match(m_mw->backgroundTextureScript());
    const QString scriptImage = ms.hasMatch() ? QFileInfo(ms.captured(1).trimmed()).fileName() : QString();

    auto name = [](const QString &f) { return f.isEmpty() ? QStringLiteral("default") : f; };
    QStringList bad;
    if (saved.bgTextureEnabled != on)
        bad << QStringLiteral("il Save scriverebbe enabled %1, motore %2")
                   .arg(onOff(saved.bgTextureEnabled), onOff(on));
    if (!on) {
        if (!saved.bgTextureCode.trimmed().isEmpty())
            bad << QStringLiteral("sfondo spento ma il Save scriverebbe il codice \"%1\"")
                       .arg(saved.bgTextureCode.simplified().left(60));
        if (!saved.bgLibName.isEmpty())
            bad << QStringLiteral("sfondo spento ma il Save scriverebbe l'ancora \"%1\"").arg(saved.bgLibName);
        if (!engineDefault)
            bad << QStringLiteral("sfondo spento con %1 in GPU: riaccendendo ricomparirebbe").arg(shown);
    } else {
        // L'immagine nel motore e' quella che si salva e che lo script nomina,
        // anche sotto uno script (che puo' campionarla da iChannel0).
        if (savedImage != shown)
            bad << QStringLiteral("a schermo %1, il Save scriverebbe %2").arg(name(shown), name(savedImage));
        if (scriptImage != shown)
            bad << QStringLiteral("a schermo %1, lo script dice %2").arg(name(shown), name(scriptImage));
    }
    if (!expectedImage.isNull() && on && shown != expectedImage)
        bad << QStringLiteral("a schermo %1, atteso %2").arg(name(shown), name(expectedImage));

    check(bad.isEmpty(), QStringLiteral("%1 -> sfondo %2%3%4")
                             .arg(step, onOff(on),
                                  on ? QStringLiteral(", ") + name(shown) : QString(),
                                  bad.isEmpty() ? QString() : QStringLiteral(": ") + bad.join(QStringLiteral("; "))));
}

void ScenarioTest::checkSurfaceControls(const QString &step)
{
    const QStringList bad = surfaceControlsProblems();
    check(bad.isEmpty(), QStringLiteral("%1 -> comandi superficie %2%3")
                             .arg(step, m_mw->editingBackground() ? QStringLiteral("spenti") : QStringLiteral("accesi"),
                                  bad.isEmpty() ? QString() : QStringLiteral(": ") + bad.join(QStringLiteral("; "))));
}

QStringList ScenarioTest::surfaceControlsProblems()
{
    Ui::MainWindow *ui = m_mw->ui;
    const bool onBg = m_mw->editingBackground();
    const bool rm   = ui->tabModeSelector->currentIndex() == 1;
    const bool wire = !rm && ui->radioWF->isChecked();

    // Radio Border spento anche su una superficie chiusa, bordo acceso o no (la
    // sonda dei lati coperti, GLWidget::borderAvailability).
    GLWidget *gl = ui->glWidget;
    const bool closed = gl->borderAvailability() == GLWidget::BorderAvailability::None;

    // isEnabled() tiene conto dei contenitori: e' cio' che l'utente puo' cliccare.
    struct Want { const char *name; QWidget *w; bool on; };
    const QList<Want> wants = {
        // I tre radio del bersaglio stanno nei riquadri che il gate spegne: sono
        // la via del ritorno e devono restare cliccabili.
        { "radio Surface",      ui->radioSurface,    true },
        { "radio Border",       ui->radioBorder,     !rm && !closed },
        { "radio Background",   ui->radioBackground, true },
        { "Base",               ui->radioBasic,      !onBg },
        { "Phong",              ui->radioPhong,      !onBg },
        { "Wireframe",          ui->radioWF,         !onBg && !rm },
        { "densita' wireframe", ui->btnWireUPlus,    !onBg && wire },
        // Light segue la SUPERFICIE: col bersaglio Border i radio mostrano il
        // bordo, ma luce e trasparenza restano della superficie.
        { "Light",              ui->lightSlider,     !onBg && !(m_mw->editingBorder()
                                                                ? (!rm && m_mw->m_scene.renderMode == 2)
                                                                : wire) },
        // Headlight e la luce della superficie seguono Light, per tutti e due i
        // tipi (2026-12-17).
        { "Headlight",          ui->fillLightSlider, !onBg && !(m_mw->editingBorder()
                                                                ? (!rm && m_mw->m_scene.renderMode == 2)
                                                                : wire) },
        { "Lighting",           ui->comboLightStyle, !onBg && !(m_mw->editingBorder()
                                                                ? (!rm && m_mw->m_scene.renderMode == 2)
                                                                : wire) },
        { "FOV",                ui->fovSliderMain,   !onBg },
        // Gli slider RGB no: in Background seguono la texture dello sfondo
        // (spenti se e' un'immagine, che non usa colori) -- onColorTargetChanged.
    };
    QStringList bad;
    for (const Want &x : wants)
        if (x.w && x.w->isEnabled() != x.on)
            bad << QStringLiteral("%1 %2 (atteso %3)").arg(QString::fromLatin1(x.name),
                                                           x.w->isEnabled() ? QStringLiteral("acceso") : QStringLiteral("spento"),
                                                           x.on ? QStringLiteral("acceso") : QStringLiteral("spento"));
    // Trasparenza: spenta in Background; su Surface ha anche la guardia dei
    // campi a prodotto in RM (syncImplicitAlphaSlider), quindi solo il caso spento.
    if (onBg && ui->alphaSlider->isEnabled())
        bad << QStringLiteral("Transparency accesa (attesa spenta)");
    const QString light = lightProblem();
    if (!light.isEmpty()) bad << light;
    const QString target = editTargetProblem();
    if (!target.isEmpty()) bad << target;
    return bad;
}

QString ScenarioTest::presetDisplacement(const QString &rel, LibraryType type)
{
    LibraryManager lm;
    return lm.parseJson(m_root + QLatin1Char('/') + rel, type).displacementCode;
}

void ScenarioTest::checkDisplacement(const QString &step, const QString &expected, bool pendingEdit)
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    const QString field  = ui->lineVariations->toPlainText().trimmed();
    const QString engine = gl->currentDisplacementCode().trimmed();
    const bool rm = ui->tabModeSelector->currentIndex() == 1;

    PresetSerializer::MotionRunState run;
    run.rotating = gl->isAnimating();
    run.path4D   = m_mw->pathRunning(CameraPaths::Path4D);
    run.path3D   = m_mw->pathRunning(CameraPaths::Path3D);
    const QString saved = m_mw->m_presetSerializer
                              ->captureMotionState(m_record, run, true).displacementCode.trimmed();

    auto brief = [](const QString &c) {
        if (c.isEmpty()) return QStringLiteral("(vuoto)");
        const QString first = c.section(QLatin1Char('\n'), 0, 0).simplified();
        return QStringLiteral("\"%1\" (%2 car.)").arg(first.left(40)).arg(c.size());
    };

    QStringList bad;
    if (!expected.isNull() && field != expected.trimmed())
        bad << QStringLiteral("campo %1, atteso %2").arg(brief(field), brief(expected.trimmed()));
    if (!pendingEdit && engine != field)
        bad << QStringLiteral("motore %1, campo %2").arg(brief(engine), brief(field));
    if (!rm && (!engine.isEmpty() || !field.isEmpty()))
        bad << QStringLiteral("in parametrico: motore %1, campo %2").arg(brief(engine), brief(field));
    if (rm && saved != field)
        bad << QStringLiteral("il Save scriverebbe %1, campo %2").arg(brief(saved), brief(field));

    check(bad.isEmpty(), QStringLiteral("%1 -> displacement %2%3")
                             .arg(step, brief(field),
                                  bad.isEmpty() ? QString() : QStringLiteral(": ") + bad.join(QStringLiteral("; "))));
}

LibraryItem ScenarioTest::captureSave()
{
    GLWidget *gl = m_mw->ui->glWidget;
    PresetSerializer::MotionRunState run;
    run.rotating = gl->isAnimating();
    run.path4D   = m_mw->pathRunning(CameraPaths::Path4D);
    run.path3D   = m_mw->pathRunning(CameraPaths::Path3D);
    return m_mw->m_presetSerializer->captureMotionState(m_record, run, true);
}

QString ScenarioTest::presetTextureCode(const QString &rel, LibraryType type, bool dropImage)
{
    LibraryManager lm;
    const LibraryItem it = lm.parseJson(m_root + QLatin1Char('/') + rel, type);
    // Le texture di libreria parametriche portano il codice in scriptCode, quelle
    // Ray Marching in textureCode (scriptCode e' il ripiego dei preset vecchi):
    // stessa scelta di handleTextureSelection.
    return graphicsOf(it.textureCode.isEmpty() ? it.scriptCode : it.textureCode, dropImage);
}

bool ScenarioTest::selectSound(const QString &rel)
{
    const QList<LibraryItem> &list = m_mw->m_libraryManager.m_sounds;
    for (int i = 0; i < list.size(); ++i) {
        if (QDir::fromNativeSeparators(list.at(i).filePath).endsWith(rel)) {
            // Come un click sulla voce dell'albero Sounds: l'indice viaggia nel ruolo UserRole+3.
            QTreeWidgetItem item;
            item.setData(0, Qt::UserRole + 3, i);
            m_mw->onSoundItemClicked(&item, 0);
            if (m_mw->m_audioController) m_mw->m_audioController->stopAll();
            wait(400);
            return true;
        }
    }
    check(false, QStringLiteral("suono non trovato nella libreria dell'app: ") + rel);
    return false;
}

void ScenarioTest::pressEnter(QWidget *w)
{
    // Il tasto Invio vero: lo vede il filtro dei campi (EnterApplyFilter) e, per
    // i QLineEdit, parte anche editingFinished.
    w->setFocus();
    QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QKeyEvent release(QEvent::KeyRelease, Qt::Key_Return, Qt::NoModifier);
    QCoreApplication::sendEvent(w, &press);
    QCoreApplication::sendEvent(w, &release);
    wait(800);
}

void ScenarioTest::typeInField(QLineEdit *l, const QString &text)
{
    // Digitazione vera (textEdited): setText per Qt e' una scrittura del
    // programma, e i campi limite applicano con Invio solo cio' che e' stato
    // digitato.
    l->setFocus();
    l->selectAll();
    l->insert(text);
    wait(100);
}

void ScenarioTest::applyEquationEdit(QWidget *field)
{
    // Come fa l'utente: con l'animazione in corso il tasto del dock dice Stop e
    // la modifica si applica con Invio nel campo; da fermo l'Invio la lascia in
    // sospeso e si applica col tasto Run.
    QPushButton *run = m_mw->ui->btnRunParametric;
    if (m_mw->isEquationModuleMoving()) {
        pressEnter(field);
    } else if (run->isEnabled()) {
        run->click();
        wait(800);
    } else {
        check(false, QStringLiteral("modifica alle equazioni ma tasto Run spento e animazione ferma"));
    }
}

void ScenarioTest::pressNew()
{
    m_discardOnPrompt = true;
    m_mw->onNewSceneClicked();
    wait(600);
    m_discardOnPrompt = false;
}

void ScenarioTest::setScriptMode(int mode)
{
    for (int i = 0; i < 3 && m_mw->m_currentScriptMode != mode; ++i) {
        m_mw->onToggleScriptMode();
        wait(100);
    }
}

void ScenarioTest::checkTextureCode(const QString &step, const QString &expected, bool pendingEdit)
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    const bool rm = ui->tabModeSelector->currentIndex() == 1;
    const QString saved = graphicsOf(captureSave().textureCode, /*dropImage=*/false);
    const QString rmField  = ui->lineTexture->toPlainText().trimmed();
    const QString rmEngine = gl->currentTextureCode().trimmed();

    QStringList bad;
    QString shown;
    if (rm) {
        // RAY MARCHING: il campo lineTexture e' l'intenzione (il Save lo scrive
        // anche non eseguito, come ogni editor), il motore l'applicato.
        shown = rmField;
        if (!expected.isNull() && rmField != expected.trimmed())
            bad << QStringLiteral("campo %1, atteso %2").arg(briefCode(rmField), briefCode(expected.trimmed()));
        if (!pendingEdit && rmEngine != rmField)
            bad << QStringLiteral("motore %1, campo %2").arg(briefCode(rmEngine), briefCode(rmField));
        if (saved != rmField)
            bad << QStringLiteral("il Save scriverebbe %1, campo %2").arg(briefCode(saved), briefCode(rmField));
    } else {
        // PARAMETRICO: l'intenzione e' lo script della texture di superficie (il
        // suo slot, di cui l'editor e' la vista). L'applicato e'
        // m_scene.surfaceTextureCode, e il motore deve compilare quello (senza codice:
        // la scacchiera di default, o niente sopra un'immagine).
        if (!rmField.isEmpty() || !rmEngine.isEmpty())
            bad << QStringLiteral("in parametrico: campo RM %1, motore RM %2")
                       .arg(briefCode(rmField), briefCode(rmEngine));
        const QString intent = graphicsOf(m_mw->surfaceTextureScript(), true);
        const QString applied = graphicsOf(m_mw->m_scene.surfaceTextureCode, true);
        const QString engine  = graphicsOf(gl->currentParametricTextureCode(), true);
        shown = intent;
        if (!expected.isNull() && intent != expected.trimmed())
            bad << QStringLiteral("editor %1, atteso %2").arg(briefCode(intent), briefCode(expected.trimmed()));
        if (!pendingEdit && applied != intent)
            bad << QStringLiteral("applicata %1, editor %2").arg(briefCode(applied), briefCode(intent));
        if (m_mw->m_scene.surfaceTextureState) {
            const QString want = !applied.isEmpty() ? applied
                               : m_mw->surfaceHasImage() ? QString()
                                                     : TextureCode::defaultMeshCode();
            if (engine != want)
                bad << QStringLiteral("motore %1, applicata %2").arg(briefCode(engine), briefCode(want));
        } else if (!engine.isEmpty()) {
            // Texture spenta: il motore non deve tenersi compilato il codice di
            // prima (come il rilievo e la texture Ray Marching fuori dal loro modo).
            bad << QStringLiteral("texture spenta ma il motore compila ancora %1").arg(briefCode(engine));
        }
        if (graphicsOf(saved, true) != intent)
            bad << QStringLiteral("il Save scriverebbe %1, editor %2")
                       .arg(briefCode(graphicsOf(saved, true)), briefCode(intent));
    }

    if (!scriptEditorProblem().isEmpty()) bad << scriptEditorProblem();
    if (!rmFieldsProblem().isEmpty()) bad << rmFieldsProblem();

    check(bad.isEmpty(), QStringLiteral("%1 -> codice %2%3")
                             .arg(step, briefCode(shown),
                                  bad.isEmpty() ? QString() : QStringLiteral(": ") + bad.join(QStringLiteral("; "))));
}

QString ScenarioTest::rmFieldsProblem() const
{
    // I quattro campi Ray Marching sono l'editor dello stato m_scene.rm: stesso testo.
    Ui::MainWindow *ui = m_mw->ui;
    struct F { const char *name; QPlainTextEdit *edit; const QString &state; };
    const F fs[] = { { "equazione", ui->lineEquation, m_mw->m_scene.rm.equation },
                     { "Cross Section", ui->lineEquationCrossSection, m_mw->m_scene.rm.crossSection },
                     { "texture", ui->lineTexture, m_mw->m_scene.rm.texture },
                     { "rilievo", ui->lineVariations, m_mw->m_scene.rm.displacement } };
    for (const F &f : fs) {
        if (f.edit && f.edit->toPlainText() != f.state)
            return QStringLiteral("Ray Marching, %1: lo stato ha %2, il campo %3")
                .arg(QString::fromLatin1(f.name), briefCode(f.state), briefCode(f.edit->toPlainText()));
    }
    return QString();
}

QString ScenarioTest::lineFieldsProblem() const
{
    QStringList bad;
    for (const auto &f : m_mw->lineFieldTable()) {
        if (!f.first) continue;
        if (*f.second != f.first->text())
            bad << QStringLiteral("%1: stato \"%2\", campo \"%3\"")
                       .arg(f.first->objectName(), *f.second, f.first->text());
    }
    return bad.join(QStringLiteral("; "));
}

QString ScenarioTest::scriptEditorProblem() const
{
    // L'editor del dock Script e' la VISTA dello slot che il dock mostra:
    // stesso testo, a meno degli a capo che il widget normalizza.
    auto canon = [](QString t) { t.replace(QLatin1String("\r\n"), QLatin1String("\n")); return t; };
    const QString shown = canon(m_mw->ui->txtScriptEditor->toPlainText());
    const QString slot  = canon(m_mw->scriptText(m_mw->shownScriptSlot()));
    if (shown == slot) return QString();
    return QStringLiteral("l'editor del dock Script mostra %1, il suo slot ha %2")
        .arg(briefCode(shown), briefCode(slot));
}

void ScenarioTest::setConstantBySlider(const QString &letter, double value)
{
    Ui::MainWindow *ui = m_mw->ui;
    const QMap<QString, QSlider *> sliders = {
        { QStringLiteral("A"), ui->aSlider }, { QStringLiteral("B"), ui->bSlider },
        { QStringLiteral("C"), ui->cSlider }, { QStringLiteral("D"), ui->dSlider },
        { QStringLiteral("E"), ui->eSlider }, { QStringLiteral("F"), ui->fSlider },
        { QStringLiteral("S"), ui->sSlider } };
    QSlider *s = sliders.value(letter);
    if (!s) return;
    // Come il dito: trascina (valueChanged) e rilascia (sliderReleased).
    s->setValue(qRound(value * 100.0));
    emit s->sliderReleased();
    wait(400);
}

void ScenarioTest::setConstantByField(const QString &letter, const QString &text)
{
    Ui::MainWindow *ui = m_mw->ui;
    const QMap<QString, QLineEdit *> lines = {
        { QStringLiteral("A"), ui->lineA }, { QStringLiteral("B"), ui->lineB },
        { QStringLiteral("C"), ui->lineC }, { QStringLiteral("D"), ui->lineD },
        { QStringLiteral("E"), ui->lineE }, { QStringLiteral("F"), ui->lineF },
        { QStringLiteral("S"), ui->lineS } };
    QLineEdit *l = lines.value(letter);
    if (!l) return;
    // Come la tastiera: testo e Invio (editingFinished).
    l->setText(text);
    emit l->editingFinished();
    wait(600);
}

void ScenarioTest::checkConstants(const QString &step, const QMap<QString, double> &expected)
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    struct K { const char *letter; QLineEdit *line; QSlider *slider; float field; float saved; };
    const MainWindow::CascadeConstants k = m_mw->resolveCascadeConstants(false);
    const LibraryItem sv = captureSave();
    const QList<K> ks = {
        { "A", ui->lineA, ui->aSlider, k.a, sv.a }, { "B", ui->lineB, ui->bSlider, k.b, sv.b },
        { "C", ui->lineC, ui->cSlider, k.c, sv.c }, { "D", ui->lineD, ui->dSlider, k.d, sv.d },
        { "E", ui->lineE, ui->eSlider, k.e, sv.e }, { "F", ui->lineF, ui->fSlider, k.f, sv.f },
        { "S", ui->lineS, ui->sSlider, k.s, sv.s } };
    const QMap<QString, float> &engine = gl->getConstantsMap();
    auto num = [](double v) { return QString::number(v, 'g', 6); };

    QStringList bad, shown;
    for (const K &c : ks) {
        const QString L = QString::fromLatin1(c.letter);
        const bool isS = L == QLatin1String("S");
        const double def = isS ? 0.0 : 1.0;
        // Il MOTORE usa il valore del campo.
        const float e = engine.value(L, float(def));
        if (qAbs(e - c.field) > 1e-4f)
            bad << QStringLiteral("%1: motore %2, campo %3").arg(L, num(e), num(c.field));
        // Lo SLIDER mostra il campo (passo 0.01; puo' saturare ai suoi estremi).
        const double sl = c.slider->value() / 100.0;
        const bool saturated = c.slider->value() == c.slider->minimum()
                               || c.slider->value() == c.slider->maximum();
        if (qAbs(sl - c.field) > 0.0101 && !saturated)
            bad << QStringLiteral("%1: slider %2, campo %3").arg(L, num(sl), num(c.field));
        // Il SAVE scrive il campo.
        if (qAbs(c.saved - c.field) > 1e-5f)
            bad << QStringLiteral("%1: il Save scriverebbe %2, campo %3").arg(L, num(c.saved), num(c.field));
        // Campo e slider si accendono e spengono insieme; una costante SPENTA
        // (nessun modulo la usa) sta al suo valore neutro.
        if (c.line->isEnabled() != c.slider->isEnabled())
            bad << QStringLiteral("%1: campo %2, slider %3").arg(L, onOff(c.line->isEnabled()), onOff(c.slider->isEnabled()));
        if (!c.line->isEnabled() && qAbs(c.field - def) > 1e-6)
            bad << QStringLiteral("%1 spenta ma vale %2").arg(L, num(c.field));
        if (expected.contains(L) && qAbs(expected.value(L) - c.field) > 1e-4)
            bad << QStringLiteral("%1 vale %2, atteso %3").arg(L, num(c.field), num(expected.value(L)));
        if (c.line->isEnabled()) shown << QStringLiteral("%1=%2").arg(L, num(c.field));
    }
    // Lo STATO (m_scene.constants) e' cio' che i campi mostrano.
    for (MainWindow::ConstField f : MainWindow::constantFields()) {
        const QString t = m_mw->constantFieldEdit(f)->text();
        if (m_mw->m_scene.constants.*f != t)
            bad << QStringLiteral("%1: stato \"%2\", campo \"%3\"")
                       .arg(MainWindow::constantName(f), m_mw->m_scene.constants.*f, t);
    }

    const QString steps = stepsProblem();
    if (!steps.isEmpty()) bad << steps;

    check(bad.isEmpty(), QStringLiteral("%1 -> costanti %2%3")
                             .arg(step, shown.isEmpty() ? QStringLiteral("(nessuna in uso)")
                                                        : shown.join(QLatin1Char(' ')),
                                  bad.isEmpty() ? QString() : QStringLiteral(": ") + bad.join(QStringLiteral("; "))));
}

QString ScenarioTest::masterState() const
{
    const MainWindow::MasterActivity a = m_mw->masterActivity();
    QStringList off;
    if (a.eqAvailable && !a.eqRunning)         off << QStringLiteral("equazioni");
    if (a.texAvailable && !a.texRunning)       off << QStringLiteral("texture");
    if (a.bgAvailable && !a.bgRunning)         off << QStringLiteral("sfondo");
    if (a.borderAvailable && !a.borderRunning) off << QStringLiteral("bordo");
    if (a.cameraAvailable && !a.cameraRunning) off << QStringLiteral("camera");
    if (a.audioAvailable && !a.audioRunning)   off << QStringLiteral("suono");
    const QString label = m_mw->m_btnStart ? m_mw->m_btnStart->text().toUpper() : QString();
    return off.isEmpty() ? label : label + QStringLiteral(", spenti: ") + off.join(QStringLiteral(", "));
}

QString ScenarioTest::lightProblem()
{
    // LUCE: globale, l'unica copia e' nel motore; lo slider la mostra (anche in
    // ambito "Mesh") e il Save la scrive.
    Ui::MainWindow *ui = m_mw->ui;
    const float engine = ui->glWidget->globalLightIntensity();
    QStringList bad;
    if (ui->lightSlider->value() != qRound(engine * 100.0f))
        bad << QStringLiteral("luce: slider %1, motore %2").arg(ui->lightSlider->value()).arg(engine);
    const double saved = captureSave().lightIntensity;
    if (qAbs(saved - engine) > 0.006)
        bad << QStringLiteral("luce: il Save scriverebbe %1, motore %2").arg(saved).arg(engine);
    return bad.join(QStringLiteral("; "));
}

QString ScenarioTest::stepsProblem()
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    const int slider = ui->stepSlider->value();
    QStringList bad;
    if (m_mw->m_scene.steps != slider)
        bad << QStringLiteral("Steps: stato %1, slider %2").arg(m_mw->m_scene.steps).arg(slider);
    if (ui->lineSteps->text().trimmed() != QString::number(slider))
        bad << QStringLiteral("campo Steps \"%1\", slider %2").arg(ui->lineSteps->text()).arg(slider);
    const bool rm = ui->tabModeSelector->currentIndex() == 1;
    const int engine = rm ? gl->raySteps() : gl->getEngine()->getNumU();
    if (engine != slider)
        bad << QStringLiteral("%1 nel motore %2, slider %3")
                   .arg(rm ? QStringLiteral("Ray Steps") : QStringLiteral("risoluzione"))
                   .arg(engine).arg(slider);
    const int saved = captureSave().steps;
    if (saved != slider)
        bad << QStringLiteral("il Save scriverebbe steps %1, slider %2").arg(saved).arg(slider);
    return bad.join(QStringLiteral("; "));
}

void ScenarioTest::checkMotion(const QString &step, const QString &expectRunning, bool pendingEdit)
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    SurfaceEngine *engine = gl->getEngine();
    const LibraryItem sv = captureSave();
    QStringList bad;

    const bool t4 = m_mw->pathRunning(CameraPaths::Path4D);
    const bool t3 = m_mw->pathRunning(CameraPaths::Path3D);
    const bool rot = gl->isAnimating();
    const bool rm = ui->tabModeSelector->currentIndex() == 1;
    const bool keep4D = !rm || ui->subTabImplicit->currentIndex() == 1;
    const QString running = t3 ? QStringLiteral("path3D") : t4 ? QStringLiteral("path4D")
                          : rot ? QStringLiteral("rotation") : QStringLiteral("none");

    // VISTE dei due path.
    auto viewName = [](int m) {
        return m == ModeTangential ? QStringLiteral("Tangent View") : QStringLiteral("Center View");
    };
    if (ui->pushView->text() != viewName(m_mw->m_scene.pathViewMode4D))
        bad << QStringLiteral("vista 4D: tasto \"%1\", membro %2").arg(ui->pushView->text(), viewName(m_mw->m_scene.pathViewMode4D));
    if (ui->pushView3D->text() != viewName(m_mw->m_scene.pathViewMode3D))
        bad << QStringLiteral("vista 3D: tasto \"%1\", membro %2").arg(ui->pushView3D->text(), viewName(m_mw->m_scene.pathViewMode3D));
    if (sv.pathMode4D != int(m_mw->m_scene.pathViewMode4D) || sv.pathMode3D != int(m_mw->m_scene.pathViewMode3D))
        bad << QStringLiteral("viste: il Save scriverebbe %1/%2").arg(sv.pathMode4D).arg(sv.pathMode3D);

    // VELOCITA' dei path: lo stato (m_scene.pathSpeed3D/4D) e' cio' che gli slider
    // mostrano e che il Save scrive.
    if (m_mw->m_scene.pathSpeed3D != ui->speed3DSlider->value() || m_mw->m_scene.pathSpeed4D != ui->speed4DSlider->value())
        bad << QStringLiteral("velocita' path: stato %1/%2, slider %3/%4")
                   .arg(m_mw->m_scene.pathSpeed3D).arg(m_mw->m_scene.pathSpeed4D)
                   .arg(ui->speed3DSlider->value()).arg(ui->speed4DSlider->value());
    if (sv.speedPath3D != m_mw->m_scene.pathSpeed3D || sv.speedPath4D != (keep4D ? m_mw->m_scene.pathSpeed4D : 0))
        bad << QStringLiteral("velocita' path: il Save scriverebbe %1/%2").arg(sv.speedPath3D).arg(sv.speedPath4D);

    // VELOCITA' delle rotazioni: l'etichetta e' cio' che i tasti +/- leggono.
    struct Rot { const char *name; QLabel *label; float engine; float saved; bool is4D; };
    const Rot rots[] = {
        { "precessione", ui->lblPrecVal, gl->getPrecessionSpeed(), sv.speedPrec, false },
        { "nutazione", ui->lblNutVal, gl->getNutationSpeed(), sv.speedNut, false },
        { "spin", ui->lblSpinVal, gl->getSpinSpeed(), sv.speedSpin, false },
        { "omega", ui->lblOmegaVal, gl->getOmegaSpeed(), sv.speedOmega, true },
        { "phi", ui->lblPhiVal, gl->getPhiSpeed(), sv.speedPhi, true },
        { "psi", ui->lblPsiVal, gl->getPsiSpeed(), sv.speedPsi, true },
    };
    for (const Rot &r : rots) {
        const float shown = r.label->text().trimmed().replace(QLatin1Char(','), QLatin1Char('.')).toFloat();
        if (qAbs(shown - r.engine) > 0.006f)
            bad << QStringLiteral("%1: etichetta %2, motore %3").arg(QLatin1String(r.name), r.label->text()).arg(r.engine);
        const float expected = (r.is4D && !keep4D) ? 0.0f : r.engine;
        if (qAbs(r.saved - expected) > 1e-4f)
            bad << QStringLiteral("%1: il Save scriverebbe %2, motore %3").arg(QLatin1String(r.name)).arg(r.saved).arg(r.engine);
    }

    // TASTI E TIMER.
    if ((ui->btnDeparture->text() == QLatin1String("STOP")) != t4)
        bad << QStringLiteral("tasto Departure 4D \"%1\" ma il path 4D %2").arg(ui->btnDeparture->text(), t4 ? "gira" : "e' fermo");
    if ((ui->btnDeparture3D->text() == QLatin1String("STOP")) != t3)
        bad << QStringLiteral("tasto Departure 3D \"%1\" ma il path 3D %2").arg(ui->btnDeparture3D->text(), t3 ? "gira" : "e' fermo");
    if ((ui->btnStart_2->text() == QLatin1String("STOP")) != rot)
        bad << QStringLiteral("tasto GO \"%1\" ma le rotazioni %2").arg(ui->btnStart_2->text(), rot ? "girano" : "sono ferme");
    if (gl->isPathAnimating() != (t4 || t3))
        bad << QStringLiteral("motore: path in corsa %1, timer %2").arg(onOff(gl->isPathAnimating()), onOff(t4 || t3));
    if (int(t4) + int(t3) + int(rot) > 1)
        bad << QStringLiteral("piu' moti camera insieme (4D %1, 3D %2, rotazioni %3)").arg(onOff(t4), onOff(t3), onOff(rot));
    if (running != QLatin1String("none") && m_mw->m_scene.lastCameraMotion != running)
        bad << QStringLiteral("gira %1 ma l'ultimo moto avviato e' \"%2\"").arg(running, m_mw->m_scene.lastCameraMotion);
    if (running != QLatin1String("none") && sv.activeMotion != running)
        bad << QStringLiteral("gira %1 ma il Save scriverebbe activeMotion \"%2\"").arg(running, sv.activeMotion);
    if (!expectRunning.isNull() && running != expectRunning)
        bad << QStringLiteral("in corsa: %1, atteso %2").arg(running, expectRunning);

    // FOV.
    if (qAbs(m_mw->m_scene.fov - ui->fovSliderMain->value()) > 0.5f)
        bad << QStringLiteral("FOV: slider %1, stato %2").arg(ui->fovSliderMain->value()).arg(m_mw->m_scene.fov);
    if (qAbs(gl->cameraFov() - ui->fovSliderMain->value()) > 0.5f)
        bad << QStringLiteral("FOV: slider %1, proiezione del motore %2").arg(ui->fovSliderMain->value()).arg(gl->cameraFov());
    if (qAbs(sv.fov3D - m_mw->m_scene.fov) > 0.01f || qAbs(sv.fov4D - m_mw->m_scene.fov) > 0.01f)
        bad << QStringLiteral("FOV: il Save scriverebbe %1/%2").arg(sv.fov3D).arg(sv.fov4D);

    // PATH APPLICATO: a path in corsa il motore valuta le equazioni dei campi.
    auto field = [](QLineEdit *l) {
        QString t = l->text().trimmed();
        return t.isEmpty() ? QStringLiteral("0") : t.replace(QLatin1Char(','), QLatin1Char('.'));
    };
    if (t4) {
        const QStringList fields = { field(ui->lineX_P), field(ui->lineY_P), field(ui->lineZ_P), field(ui->lineP_P),
                                     field(ui->lineAlpha_P), field(ui->lineBeta_P), field(ui->lineGamma_P) };
        if (!engine->path4DCompiled())
            bad << QStringLiteral("il path 4D gira ma il motore non ha un path valido");
        else if (!pendingEdit && engine->appliedPath4D() != fields)
            bad << QStringLiteral("path 4D: campi [%1], motore [%2]").arg(fields.join(QStringLiteral(" | ")),
                                                                       engine->appliedPath4D().join(QStringLiteral(" | ")));
        else if (pendingEdit && engine->appliedPath4D() == fields)
            bad << QStringLiteral("path 4D: la modifica in sospeso e' gia' nel motore");
    }
    if (t3) {
        const QStringList fields = { field(ui->lineX_P3D), field(ui->lineY_P3D), field(ui->lineZ_P3D), field(ui->lineR_P3D) };
        if (!engine->path3DCompiled())
            bad << QStringLiteral("il path 3D gira ma il motore non ha un path valido");
        else if (!pendingEdit && engine->appliedPath3D() != fields)
            bad << QStringLiteral("path 3D: campi [%1], motore [%2]").arg(fields.join(QStringLiteral(" | ")),
                                                                       engine->appliedPath3D().join(QStringLiteral(" | ")));
        else if (pendingEdit && engine->appliedPath3D() == fields)
            bad << QStringLiteral("path 3D: la modifica in sospeso e' gia' nel motore");
    }
    // Il Save scrive i campi (l'intenzione), in corsa o no.
    if (sv.path4D_x != ui->lineX_P->text() || sv.path4D_alpha != ui->lineAlpha_P->text()
        || sv.path3D_x != ui->lineX_P3D->text() || sv.path3D_roll != ui->lineR_P3D->text())
        bad << QStringLiteral("path: il Save non scriverebbe i campi");

    if (!lineFieldsProblem().isEmpty()) bad << lineFieldsProblem();
    check(bad.isEmpty(), QStringLiteral("%1 -> moti (%2)%3")
                             .arg(step, running, bad.isEmpty() ? QString() : QStringLiteral(": ") + bad.join(QStringLiteral("; "))));
}

void ScenarioTest::checkDirty(const QString &step, bool scene, bool texture, bool sound)
{
    const bool s = m_mw->hasUnsavedWork();
    const bool t = m_mw->textureModuleDirty();
    const bool a = m_mw->soundModuleDirty();
    auto names = [](bool sc, bool tx, bool sn) {
        QStringList l;
        if (sc) l << QStringLiteral("scena");
        if (tx) l << QStringLiteral("texture");
        if (sn) l << QStringLiteral("suono");
        return l.isEmpty() ? QStringLiteral("niente") : l.join(QStringLiteral(" + "));
    };
    const bool flags = (s == scene && t == texture && a == sound);
    // Di passaggio, la luce (tra i gesti qui c'e' lo slider della luce).
    const QString light = lightProblem();
    QString why;
    if (!flags)
        why = QStringLiteral(" (l'app dice: %1; %2)")
                  .arg(names(s, t, a), m_mw->unsavedKeys().join(QStringLiteral(", ")).left(300));
    if (!light.isEmpty()) why += QStringLiteral(": ") + light;
    check(flags && light.isEmpty(), QStringLiteral("%1 -> da salvare: %2%3")
                                        .arg(step, names(scene, texture, sound), why));
}

void ScenarioTest::checkMotionDefaults(const QString &step)
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    const LibraryItem sv = captureSave();
    QStringList bad;
    if (m_mw->pathRunning(CameraPaths::Path4D) || m_mw->pathRunning(CameraPaths::Path3D)
        || gl->isAnimating())
        bad << QStringLiteral("un moto camera gira ancora");
    for (QLineEdit *l : { ui->lineX_P, ui->lineY_P, ui->lineZ_P, ui->lineP_P, ui->lineAlpha_P, ui->lineBeta_P,
                          ui->lineGamma_P, ui->lineX_P3D, ui->lineY_P3D, ui->lineZ_P3D, ui->lineR_P3D })
        if (!l->text().trimmed().isEmpty()) { bad << QStringLiteral("campo path \"%1\" non vuoto").arg(l->objectName()); break; }
    if (m_mw->m_scene.pathViewMode4D != ModeTangential || m_mw->m_scene.pathViewMode3D != ModeTangential)
        bad << QStringLiteral("vista dei path rimasta Center (4D %1, 3D %2)")
                   .arg(int(m_mw->m_scene.pathViewMode4D)).arg(int(m_mw->m_scene.pathViewMode3D));
    if (m_mw->m_scene.pathSpeed3D != 10 || m_mw->m_scene.pathSpeed4D != 10
        || ui->speed3DSlider->value() != 10 || ui->speed4DSlider->value() != 10)
        bad << QStringLiteral("velocita' dei path rimaste %1/%2 (slider %3/%4)")
                   .arg(m_mw->m_scene.pathSpeed3D).arg(m_mw->m_scene.pathSpeed4D)
                   .arg(ui->speed3DSlider->value()).arg(ui->speed4DSlider->value());
    const float speeds[] = { gl->getPrecessionSpeed(), gl->getNutationSpeed(), gl->getSpinSpeed(),
                             gl->getOmegaSpeed(), gl->getPhiSpeed(), gl->getPsiSpeed() };
    for (float v : speeds)
        if (qAbs(v) > 1e-4f) { bad << QStringLiteral("velocita' di rotazione rimaste nel motore"); break; }
    if (ui->fovSliderMain->value() != 45)
        bad << QStringLiteral("FOV rimasto %1").arg(ui->fovSliderMain->value());
    if (!m_mw->m_scene.lastCameraMotion.isEmpty())
        bad << QStringLiteral("ultimo moto avviato rimasto \"%1\"").arg(m_mw->m_scene.lastCameraMotion);
    if (sv.activeMotion != QLatin1String("none"))
        bad << QStringLiteral("il Save scriverebbe activeMotion \"%1\"").arg(sv.activeMotion);
    if (gl->getEngine()->path4DCompiled() || gl->getEngine()->path3DCompiled())
        bad << QStringLiteral("nel motore resta compilato il path di prima");
    check(bad.isEmpty(), QStringLiteral("%1 -> nessun moto, comandi ai default%2")
                             .arg(step, bad.isEmpty() ? QString() : QStringLiteral(": ") + bad.join(QStringLiteral("; "))));
}

void ScenarioTest::checkEquations(const QString &step, bool pendingEdit)
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    const LibraryItem sv = captureSave();
    const bool rm = ui->tabModeSelector->currentIndex() == 1;
    const bool script = gl->getEngine() && gl->getEngine()->isScriptModeActive();
    auto brief = [](QString t) {
        t = t.simplified();
        return t.isEmpty() ? QStringLiteral("(vuoto)") : QStringLiteral("\"%1\"").arg(t.left(48));
    };

    QStringList bad;
    QString shown;
    if (rm) {
        // RAY MARCHING: due campi (3D e Cross Section), un sotto-tab che dice
        // quale e' attivo, e il motore che compila quello.
        const QString f3D = ui->lineEquation->toPlainText();
        const QString fCS = ui->lineEquationCrossSection->toPlainText();
        const bool tabCS = m_mw->crossSectionTab();
        const QString active = tabCS ? fCS : f3D;
        if ((ui->subTabImplicit->currentIndex() == 1) != tabCS)
            bad << QStringLiteral("stato %1, linguetta %2")
                       .arg(tabCS ? QStringLiteral("Cross Section") : QStringLiteral("3D"),
                            ui->subTabImplicit->currentIndex() == 1 ? QStringLiteral("Cross Section")
                                                                     : QStringLiteral("3D"));
        shown = QStringLiteral("%1 %2").arg(tabCS ? QStringLiteral("Cross Section") : QStringLiteral("3D"),
                                            script ? QStringLiteral("(script)") : brief(active));
        if (gl->implicitUsesCrossSection() != tabCS)
            bad << QStringLiteral("sotto-tab %1, motore sul ramo %2")
                       .arg(tabCS ? QStringLiteral("Cross Section") : QStringLiteral("3D"),
                            gl->implicitUsesCrossSection() ? QStringLiteral("Cross Section") : QStringLiteral("3D"));
        if (sv.usesCrossSection != tabCS)
            bad << QStringLiteral("il Save scriverebbe implicitUsesCrossSection %1").arg(onOff(sv.usesCrossSection));
        // L'equazione compilata e' quella del campo attivo ("L = R" -> "(L) - (R)").
        auto canon = [](QString e, bool wrapPlain) {
            e.remove(QRegularExpression(QStringLiteral("\\s+")));
            if (e.contains(QLatin1Char('=')))
                return QStringLiteral("(%1)-(%2)").arg(e.section(QLatin1Char('='), 0, 0), e.section(QLatin1Char('='), 1));
            return wrapPlain ? QStringLiteral("(%1)-(0.0)").arg(e) : e;
        };
        // (il motore puo' tenere il campo cosi' com'e', o gia' nella forma "(L) - (R)")
        const QString eng = canon(gl->activeImplicitEquation(), false);
        if (!script && !pendingEdit && !active.trimmed().isEmpty()
            && eng != canon(active, true) && eng != canon(active, false))
            bad << QStringLiteral("motore %1, campo %2").arg(brief(gl->activeImplicitEquation()), brief(active));
        if (sv.implicitEq != f3D)
            bad << QStringLiteral("il Save scriverebbe l'equazione 3D %1, campo %2").arg(brief(sv.implicitEq), brief(f3D));
        if (sv.crossSectionEq != fCS)
            bad << QStringLiteral("il Save scriverebbe la Cross Section %1, campo %2").arg(brief(sv.crossSectionEq), brief(fCS));
        // LIMITI SPAZIALI x/y/z: il motore taglia dove dicono i campi (vuoto, o
        // minimo >= massimo: nessun taglio), e il Save scrive quei valori --
        // piu' la formula, quando il campo ne contiene una ("A/2").
        struct S { const char *name; QLineEdit *lo; QLineEdit *hi; float eLo, eHi, sLo, sHi;
                   QString xLo, xHi; };
        const QVector3D mn = gl->spaceRangeMin(), mx = gl->spaceRangeMax();
        const QList<S> sp = {
            { "x", ui->lineXMin, ui->lineXMax, mn.x(), mx.x(), sv.xMin, sv.xMax, sv.xMinExpr, sv.xMaxExpr },
            { "y", ui->lineYMin, ui->lineYMax, mn.y(), mx.y(), sv.yMin, sv.yMax, sv.yMinExpr, sv.yMaxExpr },
            { "z", ui->lineZMin, ui->lineZMax, mn.z(), mx.z(), sv.zMin, sv.zMax, sv.zMinExpr, sv.zMaxExpr } };
        for (const S &a : sp) {
            auto val = [this](QLineEdit *e, float def) {
                return e->text().trimmed().isEmpty() ? def : m_mw->parseLimitField(e->text());
            };
            auto formula = [](QLineEdit *e) {
                const QString t = e->text().trimmed();
                bool number = false;
                QString(t).replace(',', '.').toFloat(&number);
                return (t.isEmpty() || number) ? QString() : t;
            };
            if (a.xLo != formula(a.lo) || a.xHi != formula(a.hi))
                bad << QStringLiteral("limiti %1: il Save scriverebbe le formule '%2'..'%3', campi '%4'..'%5'")
                           .arg(QString::fromLatin1(a.name), a.xLo, a.xHi, a.lo->text(), a.hi->text());
            const float fLo = val(a.lo, -1000.0f), fHi = val(a.hi, 1000.0f);
            float wLo = fLo, wHi = fHi;
            if (wLo >= wHi) { wLo = -1000.0f; wHi = 1000.0f; }
            if (!pendingEdit && (qAbs(a.eLo - wLo) > 1e-3f || qAbs(a.eHi - wHi) > 1e-3f))
                bad << QStringLiteral("limiti %1: motore %2..%3, campi %4..%5").arg(QString::fromLatin1(a.name))
                           .arg(a.eLo).arg(a.eHi).arg(wLo).arg(wHi);
            if (qAbs(a.sLo - fLo) > 1e-3f || qAbs(a.sHi - fHi) > 1e-3f)
                bad << QStringLiteral("limiti %1: il Save scriverebbe %2..%3, campi %4..%5").arg(QString::fromLatin1(a.name))
                           .arg(a.sLo).arg(a.sHi).arg(fLo).arg(fHi);
        }
    } else {
        // PARAMETRICO: i campi X/Y/Z/P sono l'intenzione, lo snapshot dell'ultimo
        // Run l'applicato; il Save scrive i campi.
        struct F { const char *name; QPlainTextEdit *edit; MainWindow::EqField member; QString saved; };
        const QList<F> fs = {
            { "x", ui->lineX, &MainWindow::EquationTexts::x, sv.x }, { "y", ui->lineY, &MainWindow::EquationTexts::y, sv.y },
            { "z", ui->lineZ, &MainWindow::EquationTexts::z, sv.z }, { "p", ui->lineP, &MainWindow::EquationTexts::p, sv.w },
            // Composizione e vincoli: stessa regola.
            { "U", ui->lineU, &MainWindow::EquationTexts::u, sv.defU }, { "V", ui->lineV, &MainWindow::EquationTexts::v, sv.defV },
            { "W", ui->lineW, &MainWindow::EquationTexts::w, sv.defW },
            { "vincolo u", ui->lineExplicitU, &MainWindow::EquationTexts::explicitU, sv.explicitU },
            { "vincolo v", ui->lineExplicitV, &MainWindow::EquationTexts::explicitV, sv.explicitV },
            { "vincolo w", ui->lineExplicitW, &MainWindow::EquationTexts::explicitW, sv.explicitW },
            // Flusso geodetico: punto e direzione iniziali, fattore conforme.
            { "geo u0", ui->lnU, &MainWindow::EquationTexts::geoU, sv.geoU0 }, { "geo v0", ui->lnV, &MainWindow::EquationTexts::geoV, sv.geoV0 },
            { "geo w0", ui->lnW, &MainWindow::EquationTexts::geoW, sv.geoW0 }, { "geo du", ui->lndU, &MainWindow::EquationTexts::geoDU, sv.geoDU },
            { "geo dv", ui->lndV, &MainWindow::EquationTexts::geoDV, sv.geoDV }, { "geo dw", ui->lndW, &MainWindow::EquationTexts::geoDW, sv.geoDW },
            { "conforme", ui->lineConform, &MainWindow::EquationTexts::conform, sv.geoConform } };
        shown = script ? QStringLiteral("(script)") : brief(ui->lineX->toPlainText());
        for (const F &f : fs) {
            const QString field = f.edit->toPlainText();
            const QString applied = m_mw->m_eqApplied ? (*m_mw->m_eqApplied).*(f.member) : QString();
            // Lo STATO (m_scene.eq) e' il testo del campo: il campo ne e' l'editor.
            if (m_mw->m_scene.eq.*(f.member) != field)
                bad << QStringLiteral("%1: lo stato ha %2, il campo %3")
                           .arg(QString::fromLatin1(f.name), brief(m_mw->m_scene.eq.*(f.member)), brief(field));
            if (!pendingEdit && applied != field)
                bad << QStringLiteral("%1: applicata %2, campo %3").arg(QString::fromLatin1(f.name), brief(applied), brief(field));
            if (f.saved != field)
                bad << QStringLiteral("%1: il Save scriverebbe %2, campo %3").arg(QString::fromLatin1(f.name), brief(f.saved), brief(field));
        }
        // LIMITI u, v: il dominio del motore e' quello dei campi (quando ci sono:
        // con uno script il dominio puo' venire da li').
        struct L { const char *name; QLineEdit *edit; float engine; };
        SurfaceEngine *en = gl->getEngine();
        const QList<L> ls = {
            { "uMin", ui->uMinEdit, en->getUMin() }, { "uMax", ui->uMaxEdit, en->getUMax() },
            { "vMin", ui->vMinEdit, en->getVMin() }, { "vMax", ui->vMaxEdit, en->getVMax() } };
        for (const L &l : ls) {
            if (pendingEdit || script || l.edit->text().trimmed().isEmpty()) continue;
            bool ok = false;
            const float want = m_mw->parseLimitField(l.edit->text(), &ok);
            if (ok && qAbs(want - l.engine) > 1e-3f)
                bad << QStringLiteral("%1: motore %2, campo %3").arg(QString::fromLatin1(l.name))
                           .arg(l.engine).arg(want);
        }
        // SCRIPT di superficie: lo scritto (slot) e l'applicato (che il Save legge).
        if (!pendingEdit && m_mw->m_scene.surfaceScriptApplied != m_mw->m_scene.surfaceScriptText)
            bad << QStringLiteral("script: l'applicato e' diverso dallo scritto (%1 / %2)")
                       .arg(brief(m_mw->m_scene.surfaceScriptApplied), brief(m_mw->m_scene.surfaceScriptText));
    }

    if (!scriptEditorProblem().isEmpty()) bad << scriptEditorProblem();
    if (!rmFieldsProblem().isEmpty()) bad << rmFieldsProblem();
    if (!lineFieldsProblem().isEmpty()) bad << lineFieldsProblem();

    check(bad.isEmpty(), QStringLiteral("%1 -> equazioni %2%3")
                             .arg(step, shown,
                                  bad.isEmpty() ? QString() : QStringLiteral(": ") + bad.join(QStringLiteral("; "))));
}

void ScenarioTest::checkSurfaceImage(const QString &step, const QString &expectedImage)
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    static const QRegularExpression imgRe(QStringLiteral(R"(^\s*//IMG:\s*(.*)$)"),
                                          QRegularExpression::MultilineOption);
    auto imageOf = [](const QString &code) {
        const QRegularExpressionMatch m = imgRe.match(code);
        return m.hasMatch() ? QFileInfo(m.captured(1).trimmed()).fileName() : QString();
    };
    auto name = [](const QString &f) { return f.isEmpty() ? QStringLiteral("nessuna") : f; };

    const QString shown = QFileInfo(gl->surfaceImagePath()).fileName();
    const LibraryItem saved = captureSave();
    const QString savedImage = imageOf(saved.textureCode);
    const bool rm = ui->tabModeSelector->currentIndex() == 1;
    // Lo SCRIPT dice quale immagine usa (il Run senza tag la toglie): in Ray
    // Marching il campo lineTexture, in parametrico l'editor o il suo slot.
    const QString scriptImage = imageOf(rm ? ui->lineTexture->toPlainText()
                                           : m_mw->surfaceTextureScript());

    QStringList bad;
    if (saved.textureEnabled) {
        if (savedImage != shown)
            bad << QStringLiteral("a schermo %1, il Save scriverebbe %2").arg(name(shown), name(savedImage));
        if (scriptImage != shown)
            bad << QStringLiteral("a schermo %1, lo script dice %2").arg(name(shown), name(scriptImage));
    } else {
        if (!savedImage.isEmpty())
            bad << QStringLiteral("texture spenta ma il Save scriverebbe l'immagine %1").arg(savedImage);
        if (!shown.isEmpty())
            bad << QStringLiteral("texture spenta con %1 in GPU").arg(shown);
    }
    if (!expectedImage.isNull() && shown != expectedImage)
        bad << QStringLiteral("a schermo %1, attesa %2").arg(name(shown), name(expectedImage));

    check(bad.isEmpty(), QStringLiteral("%1 -> immagine %2%3")
                             .arg(step, name(shown),
                                  bad.isEmpty() ? QString() : QStringLiteral(": ") + bad.join(QStringLiteral("; "))));
}

void ScenarioTest::run()
{
    Ui::MainWindow *ui = m_mw->ui;
    auto click = [this](QAbstractButton *b) { b->click(); wait(200); };

    // Una sola sezione, per provare in fretta la parte su cui si lavora.
    if (m_only == QLatin1String("script-dock")) {
        runScriptDockScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("texture-target")) {
        runTextureTargetScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("texture-owner")) {
        runTextureOwnerScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("mesh-image")) {
        runMeshImageScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("record-texture")) {
        runRecordTextureScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("mesh-clocks")) {
        runMeshClockScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("library-folder")) {
        runLibraryFolderScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("library-paste")) {
        runLibraryPasteScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("library-rename")) {
        runLibraryRenameScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("library-clash")) {
        runLibraryNameClashScenarios();
        finish();
        return;
    }
    if (m_only.startsWith(QLatin1String("master-records"))) {
        runMasterRecordsScenarios();
        finish();
        return;
    }
    if (m_only.startsWith(QLatin1String("renderer-all"))) {
        runRendererAllScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("reset-scene")) {
        runResetSceneScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("tubes")) {
        runTubeScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("reset-button")) {
        runResetButtonScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("border")) {
        runBorderScenarios();
        finish();
        return;
    }
    if (m_only.startsWith(QLatin1String("border-audit"))) {
        runBorderAuditScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("meshes")) {
        runMeshCountScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("steps")) {
        runStepsScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("hires-probe")) {
        runHiResProbeScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("image-capture")) {
        runImageCaptureScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("video-frame")) {
        runVideoFrameScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("rec-sound-start")) {
        recordingSoundStartCheck();
        finish();
        return;
    }
    if (m_only == QLatin1String("roll")) {
        runRollScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("lighting")) {
        runLightingScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("pole-normal")) {
        runPoleNormalScenario();
        finish();
        return;
    }
    if (m_only == QLatin1String("ergosphere-inside")) {
        runErgosphereInsideScenario();
        finish();
        return;
    }
    if (m_only == QLatin1String("panorama")) {
        runPanoramaScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("path-up")) {
        runPathUpScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("flat-pan")) {
        runFlatPanScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("disabled-look")) {
        runDisabledLookScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("shape-background")) {
        runShapeBackgroundScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("load-order")) {
        runLoadOrderScenarios();
        finish();
        return;
    }
    if (m_only == QLatin1String("animated-load")) {
        runAnimatedLoadScenarios();
        finish();
        return;
    }

    // ---------------------------------------------------------------------
    // AVVIO: la superficie di default non e' lavoro dell'utente. Se qui la
    // scena risultasse da salvare, il primo preset scelto farebbe uscire
    // l'avviso su un'app appena aperta.
    m_lines.append(QStringLiteral("== Avvio =="));
    checkDirty(QStringLiteral("app appena aperta"), false, false, false);
    // Le icone del foglio di stile (frecce degli spinbox, spunta delle
    // checkbox): se mancano dal .qrc il foglio di stile non dice nulla e le
    // frecce e la spunta semplicemente non si vedono (ui/make_icons.py).
    {
        QStringList missing;
        for (const char *name : { "spin-up", "spin-down", "spin-up-off", "spin-down-off", "check" })
            if (QPixmap(QStringLiteral(":/ui/%1.png").arg(QLatin1String(name))).isNull())
                missing << QLatin1String(name);
        check(missing.isEmpty(),
              QStringLiteral("icone del foglio di stile nelle risorse (mancano: %1)")
                  .arg(missing.isEmpty() ? QStringLiteral("nessuna") : missing.join(QStringLiteral(", "))));
    }
    m_discardOnPrompt = true;
    ui->tabModeSelector->setCurrentIndex(1);  wait(1500);
    checkDirty(QStringLiteral("linguetta Ray Marching (superficie di default)"), false, false, false);
    ui->subTabImplicit->setCurrentIndex(1);  wait(1500);
    checkDirty(QStringLiteral("sotto-tab Cross Section (superficie di default)"), false, false, false);
    ui->subTabImplicit->setCurrentIndex(0);  wait(1500);
    ui->tabModeSelector->setCurrentIndex(0);  wait(1500);
    m_discardOnPrompt = false;
    checkDirty(QStringLiteral("linguetta Parametric (superficie di default)"), false, false, false);
    m_lines.append(QString());

    // ---------------------------------------------------------------------
    // SOTTO-TAB TUBES (vedi runTubeScenarios).
    runTubeScenarios();
    m_lines.append(QString());

    // ---------------------------------------------------------------------
    // ACCENSIONE DELLA TEXTURE, superficie parametrica (record in Base).
    m_lines.append(QStringLiteral("== Accensione texture: parametrico (%1) ==")
                       .arg(QString::fromLatin1(kParametricRecord)));
    if (loadRecord(QString::fromLatin1(kParametricRecord))) {
        checkTextureEnabled(QStringLiteral("record caricato"), true);
        click(ui->chkBoxTexture);   checkTextureEnabled(QStringLiteral("spenta dal checkbox"), false);
        click(ui->radioPhong);      checkTextureEnabled(QStringLiteral("poi Phong"), false);
        click(ui->chkBoxTexture);   checkTextureEnabled(QStringLiteral("riaccesa dal checkbox"), true);
        click(ui->radioWF);         checkTextureEnabled(QStringLiteral("poi Wireframe"), true);
        click(ui->radioPhong);      checkTextureEnabled(QStringLiteral("di nuovo Phong"), true);
        click(ui->radioBackground); checkTextureEnabled(QStringLiteral("entrata in Background"), true);
        click(ui->radioSurface);    checkTextureEnabled(QStringLiteral("ritorno a Surface"), true);
        click(ui->chkBoxTexture);   checkTextureEnabled(QStringLiteral("spenta in Phong"), false);
        click(ui->radioWF);         checkTextureEnabled(QStringLiteral("poi Wireframe"), false);
        click(ui->radioBasic);      checkTextureEnabled(QStringLiteral("poi Base"), false);
        click(ui->radioPhong);      checkTextureEnabled(QStringLiteral("poi Phong"), false);
        if (selectTexture(QStringLiteral("textures/Images/14.png")))
            checkTextureEnabled(QStringLiteral("immagine dalla Library"), true);
        click(ui->radioWF);         checkTextureEnabled(QStringLiteral("poi Wireframe"), true);
        if (selectTexture(QStringLiteral("textures/Images/15.png")))
            checkTextureEnabled(QStringLiteral("altra immagine scelta in Wireframe"), true);
        click(ui->radioPhong);      checkTextureEnabled(QStringLiteral("di nuovo Phong"), true);
    }

    // ---------------------------------------------------------------------
    // ACCENSIONE DELLA TEXTURE, Ray Marching.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Accensione texture: Ray Marching (%1) ==")
                       .arg(QString::fromLatin1(kImplicitRecord)));
    if (loadRecord(QString::fromLatin1(kImplicitRecord))) {
        checkTextureEnabled(QStringLiteral("record caricato"), true);
        click(ui->chkBoxTexture);   checkTextureEnabled(QStringLiteral("spenta dal checkbox"), false);
        click(ui->chkBoxTexture);   checkTextureEnabled(QStringLiteral("riaccesa dal checkbox"), true);
        click(ui->chkBoxTexture);   checkTextureEnabled(QStringLiteral("spenta di nuovo"), false);
        if (selectTexture(QStringLiteral("textures/Ray Marching/Fractal Noise FBm.json")))
            checkTextureEnabled(QStringLiteral("texture RM dalla Library"), true);
        m_mw->onStartClicked();
        wait(600);
        checkTextureEnabled(QStringLiteral("Run"), true);
    }

    // ---------------------------------------------------------------------
    // ACCENSIONE DELLA TEXTURE, multi-mesh in ambito Mesh: i gesti sulla fascia
    // non devono toccare l'intenzione ne' il motore globale.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Accensione texture: multi-mesh, ambito Mesh (%1) ==")
                       .arg(QString::fromLatin1(kMultiMeshRecord)));
    if (loadRecord(QString::fromLatin1(kMultiMeshRecord))) {
        checkTextureEnabled(QStringLiteral("record caricato"), true);
        if (!ui->radioMeshOne->isChecked()) click(ui->radioMeshOne);
        ui->spinMeshSel->setValue(1);  wait(300);
        checkTextureEnabled(QStringLiteral("fascia 1 selezionata"), true);
        click(ui->chkBoxTexture);   checkTextureEnabled(QStringLiteral("texture della fascia spenta"), true);
        click(ui->chkBoxTexture);   checkTextureEnabled(QStringLiteral("texture della fascia riaccesa"), true);
        ui->spinMeshSel->setValue(4);  wait(300);
        checkTextureEnabled(QStringLiteral("fascia 4 (senza texture propria)"), true);
        click(ui->radioWF);         checkTextureEnabled(QStringLiteral("fascia 4 in Wireframe"), true);
        click(ui->radioBasic);      checkTextureEnabled(QStringLiteral("fascia 4 di nuovo Base"), true);
        m_mw->onStartClicked();  wait(600);
        checkTextureEnabled(QStringLiteral("Run con una fascia selezionata"), true);
        click(ui->radioMeshAll);    checkTextureEnabled(QStringLiteral("ritorno ad All"), true);
        click(ui->radioWF);         checkTextureEnabled(QStringLiteral("All in Wireframe"), true);
        click(ui->radioBasic);      checkTextureEnabled(QStringLiteral("All di nuovo Base"), true);
    }

    // ---------------------------------------------------------------------
    // COLORI DELLA TEXTURE, superficie parametrica.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Colori texture: parametrico (%1) ==")
                       .arg(QString::fromLatin1(kParametricRecord)));
    if (loadRecord(QString::fromLatin1(kParametricRecord))) {
        checkTexColors(QStringLiteral("record caricato"));
        const QColor m1(QStringLiteral("#1c3664")), m2(QStringLiteral("#e28d57"));
        if (selectTexture(QStringLiteral("textures/Procedurals/Fractals/Mandelbrot.json")))
            checkTexColors(QStringLiteral("Mandelbrot dalla Library"), m1, m2);
        const QColor n2(10, 200, 30);
        setTexColorBySliders(true, n2);
        checkTexColors(QStringLiteral("colore 2 dagli slider"), m1, n2);
        click(ui->radioTexColor1);  checkTexColors(QStringLiteral("slot Colore 1"), m1, n2);
        click(ui->radioWF);         checkTexColors(QStringLiteral("poi Wireframe"), m1, n2);
        click(ui->radioPhong);      checkTexColors(QStringLiteral("poi Phong"), m1, n2);
        click(ui->radioBackground); checkTexColors(QStringLiteral("entrata in Background"), m1, n2);
        setTexColorBySliders(false, QColor(200, 10, 10));
        checkTexColors(QStringLiteral("colore dello sfondo dagli slider"), m1, n2);
        click(ui->radioSurface);    checkTexColors(QStringLiteral("ritorno a Surface"), m1, n2);
        click(ui->chkBoxTexture);   checkTexColors(QStringLiteral("texture spenta"), m1, n2);
        // Riaccendere riparte dalla scacchiera di default (clearTextureMemory
        // allo spegnimento): verde e nero, voluto.
        const QColor d1(QStringLiteral("#33cc33")), d2(Qt::black);
        click(ui->chkBoxTexture);   checkTexColors(QStringLiteral("texture riaccesa (default)"), d1, d2);
        setTexColorBySliders(false, QColor(40, 40, 160));
        checkTexColors(QStringLiteral("colore 1 dagli slider"), QColor(40, 40, 160), d2);
        m_mw->onStartClicked();  wait(600);
        checkTexColors(QStringLiteral("Run"), QColor(40, 40, 160), d2);
    }

    // ---------------------------------------------------------------------
    // COLORI DELLA TEXTURE, multi-mesh: i colori di una fascia sono suoi, i
    // globali appartengono alla superficie e li eredita chi non ne ha.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Colori texture: multi-mesh (%1) ==")
                       .arg(QString::fromLatin1(kMultiMeshRecord)));
    if (loadRecord(QString::fromLatin1(kMultiMeshRecord))) {
        checkTexColors(QStringLiteral("record caricato"));
        // Il record si apre nell'ambito salvato (qui Mesh): la texture globale
        // si sceglie in All.
        if (!ui->radioMeshAll->isChecked()) click(ui->radioMeshAll);
        checkTexColors(QStringLiteral("ambito All"));
        const QColor m1(QStringLiteral("#1c3664")), m2(QStringLiteral("#e28d57"));
        if (selectTexture(QStringLiteral("textures/Procedurals/Fractals/Mandelbrot.json")))
            checkTexColors(QStringLiteral("All: Mandelbrot dalla Library"), m1, m2);
        if (!ui->radioMeshOne->isChecked()) click(ui->radioMeshOne);
        ui->spinMeshSel->setValue(1);  wait(300);
        const QColor d1(QStringLiteral("#33cc33")), d2(Qt::black);
        checkTexColors(QStringLiteral("fascia 1 (colori propri)"), m1, m2, d1, d2);
        const QColor b1(QStringLiteral("#f2e4d8")), b2(QStringLiteral("#8a4a32"));
        if (selectTexture(QStringLiteral("textures/Procedurals/Materials/Porous Bone.json")))
            checkTexColors(QStringLiteral("fascia 1: Porous Bone dalla Library"), m1, m2, b1, b2);
        const QColor o1(250, 120, 0);
        setTexColorBySliders(false, o1);
        checkTexColors(QStringLiteral("fascia 1: colore 1 dagli slider"), m1, m2, o1, b2);
        // Fascia 4: nel record e' in wireframe e senza texture propria, quindi
        // eredita i colori globali. (Le fasce sono 15: A*B con A=3, B=5.)
        ui->spinMeshSel->setValue(4);  wait(300);
        checkTexColors(QStringLiteral("fascia 4 (eredita i globali)"), m1, m2);
        click(ui->radioBasic);
        checkTexColors(QStringLiteral("fascia 4 in Base"), m1, m2);
        click(ui->chkBoxTexture);
        checkTexColors(QStringLiteral("fascia 4: texture accesa (default)"), m1, m2, d1, d2);
        const QColor v2(0, 90, 250);
        setTexColorBySliders(true, v2);
        checkTexColors(QStringLiteral("fascia 4: colore 2 dagli slider"), m1, m2, d1, v2);
        ui->spinMeshSel->setValue(1);  wait(300);
        checkTexColors(QStringLiteral("di nuovo fascia 1"), m1, m2, o1, b2);
        click(ui->radioMeshAll);    checkTexColors(QStringLiteral("ritorno ad All"), m1, m2);
        const QColor y1(255, 255, 0);
        setTexColorBySliders(false, y1);
        checkTexColors(QStringLiteral("All: colore 1 dagli slider"), y1, m2);
        if (!ui->radioMeshOne->isChecked()) click(ui->radioMeshOne);
        ui->spinMeshSel->setValue(1);  wait(300);
        checkTexColors(QStringLiteral("fascia 1 dopo il cambio globale"), y1, m2, o1, b2);
        ui->spinMeshSel->setValue(4);  wait(300);
        checkTexColors(QStringLiteral("fascia 4 dopo il cambio globale"), y1, m2, d1, v2);
        ui->spinMeshSel->setValue(6);  wait(300);
        checkTexColors(QStringLiteral("fascia 6 (eredita i globali)"), y1, m2);
        click(ui->radioMeshAll);
    }

    // ---------------------------------------------------------------------
    // DISPLACEMENT (rilievi), Ray Marching: il campo e il motore insieme.
    const QString kDispRecord = QStringLiteral("records/Animations/Implicit/3D/Blistered Gyroid.json");
    const QString kLimestone  = QStringLiteral("textures/Ray Marching/Materials/Limestone.json");
    const QString kFbm        = QStringLiteral("textures/Ray Marching/Fractal Noise FBm.json");
    const QString kFractal    = QStringLiteral("textures/Ray Marching/Materials/Fractal Noise.json");
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Displacement: Ray Marching (%1) ==").arg(kDispRecord));
    if (loadRecord(kDispRecord)) {
        checkDisplacement(QStringLiteral("record caricato"),
                          presetDisplacement(kDispRecord, LibraryType::Motion));
        if (selectTexture(kLimestone))
            checkDisplacement(QStringLiteral("Limestone dalla Library"),
                              presetDisplacement(kLimestone, LibraryType::Texture));
        if (selectTexture(kFbm))
            checkDisplacement(QStringLiteral("texture senza rilievi dalla Library"),
                              presetDisplacement(kFbm, LibraryType::Texture));
        if (selectTexture(kFractal))
            checkDisplacement(QStringLiteral("Fractal Noise dalla Library"),
                              presetDisplacement(kFractal, LibraryType::Texture));
        click(ui->radioWF);         checkDisplacement(QStringLiteral("poi Wireframe"));
        click(ui->radioBasic);      checkDisplacement(QStringLiteral("poi Base"));
        click(ui->radioBackground); checkDisplacement(QStringLiteral("entrata in Background"));
        click(ui->radioSurface);    checkDisplacement(QStringLiteral("ritorno a Surface"));
        m_mw->onStartClicked();  wait(600);
        checkDisplacement(QStringLiteral("Run"));
        click(ui->chkBoxTexture);   checkDisplacement(QStringLiteral("texture spenta"), QStringLiteral(""));
        click(ui->chkBoxTexture);   checkDisplacement(QStringLiteral("texture riaccesa (default)"));
        // Modifica a mano: finche' non si esegue il motore resta indietro, il
        // Save scrive il campo. Il Run li riallinea.
        const QString edited = QStringLiteral("float rilievo = sin(pModel.x * 10.0);\n"
                                              "d_surf -= rilievo * 0.02;");
        ui->lineVariations->setPlainText(edited);  wait(200);
        checkDisplacement(QStringLiteral("campo modificato a mano"), edited, /*pendingEdit=*/true);
        m_mw->onStartClicked();  wait(800);
        checkDisplacement(QStringLiteral("Run dopo la modifica"), edited);
    }
    if (loadRecord(QString::fromLatin1(kParametricRecord)))
        checkDisplacement(QStringLiteral("poi un record parametrico"), QStringLiteral(""));
    const QString kTunnel = QStringLiteral("records/Paths/Implicit/3D/Torus Tunnel.json");
    if (loadRecord(kTunnel))
        checkDisplacement(QStringLiteral("poi Torus Tunnel"),
                          presetDisplacement(kTunnel, LibraryType::Motion));
    if (loadRecord(QString::fromLatin1(kImplicitRecord)))
        checkDisplacement(QStringLiteral("poi un record RM senza rilievi"),
                          presetDisplacement(QString::fromLatin1(kImplicitRecord), LibraryType::Motion));

    // ---------------------------------------------------------------------
    // SFONDO-IMMAGINE PERSO NEI RECORD. La catena: record con un'immagine di
    // sfondo, poi un record con lo sfondo SPENTO (ma col codice nel file), poi
    // si riaccende lo sfondo. Prima si vedeva l'immagine del primo e il Save
    // scriveva enabled true con codice vuoto: al reload, la default.
    const QString kRoman = QStringLiteral("records/Rotations/Parametric/Surfaces/Equations/S3/Non-orientables/Roman Surface.json");
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Sfondo: immagine persa nei record (%1, poi %2) ==")
                       .arg(QString::fromLatin1(kParametricRecord), kRoman));
    if (loadRecord(QString::fromLatin1(kParametricRecord)))
        checkBackground(QStringLiteral("record con immagine di sfondo"), QStringLiteral("8.png"));
    if (loadRecord(kRoman)) {
        checkBackground(QStringLiteral("record con lo sfondo spento"));
        click(ui->radioBackground);
        click(ui->chkBoxTexture);   checkBackground(QStringLiteral("sfondo riacceso"), QStringLiteral(""));
        if (selectTexture(QStringLiteral("textures/Images/14.png")))
            checkBackground(QStringLiteral("immagine dalla Library"), QStringLiteral("14.png"));
        click(ui->chkBoxTexture);   checkBackground(QStringLiteral("sfondo spento dal checkbox"));
        click(ui->chkBoxTexture);   checkBackground(QStringLiteral("riacceso"), QStringLiteral(""));
        click(ui->radioSurface);    checkBackground(QStringLiteral("ritorno a Surface"), QStringLiteral(""));
    }
    if (loadRecord(QString::fromLatin1(kParametricRecord)))
        checkBackground(QStringLiteral("di nuovo il record con immagine"), QStringLiteral("8.png"));
    const QString kClifford6 = QStringLiteral("records/Paths/Parametric/Surfaces/Multi Meshes/Clifford 6-Tubes Rotation.json");
    if (loadRecord(kClifford6))
        checkBackground(QStringLiteral("Clifford 6-Tubes Rotation (sfondo spento)"));

    // ---------------------------------------------------------------------
    // IMMAGINE DI SFONDO sotto uno script: resta quella nel motore finche' lo
    // script la nomina, e se ne va quando non la nomina piu'.
    const QString kBgProc = QStringLiteral("records/Animations/Parametric/Surfaces/Geodesic Flows/Breathing Hyperboloid.json");
    const QString kBgMix  = QStringLiteral("records/Rotations/Parametric/Surfaces/Geodesic Flows/H3/Poincare's Slice.json");
    const QString kBgPlasma = QStringLiteral("textures/Procedurals/Plasma.json");
    static const QRegularExpression bgImgRe(QStringLiteral(R"(^\s*//IMG:\s*(.*)$\n?)"),
                                            QRegularExpression::MultilineOption);
    auto presetBgImage = [this](const QString &rel) {
        LibraryManager lm;
        const QRegularExpressionMatch mm =
            bgImgRe.match(lm.parseJson(m_root + QLatin1Char('/') + rel, LibraryType::Motion).bgTextureCode);
        return mm.hasMatch() ? QFileInfo(mm.captured(1).trimmed()).fileName() : QString();
    };
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Sfondo: immagine e script =="));
    if (loadRecord(kBgMix))
        checkBackground(QStringLiteral("record con immagine e script di sfondo"), presetBgImage(kBgMix));
    if (loadRecord(kBgProc))
        checkBackground(QStringLiteral("poi un record con sfondo procedurale"), QStringLiteral(""));
    if (loadRecord(QString::fromLatin1(kParametricRecord))) {
        click(ui->radioBackground);
        setScriptMode(MainWindow::ScriptModeTexture);
        checkBackground(QStringLiteral("record con immagine di sfondo, dock Script sullo sfondo"), QStringLiteral("8.png"));
        if (selectTexture(kBgPlasma))
            checkBackground(QStringLiteral("procedurale sopra l'immagine"), QStringLiteral("8.png"));
        // Run dello script senza il tag: l'immagine non e' piu' nominata.
        QString noTag = ui->txtScriptEditor->toPlainText();
        noTag.remove(bgImgRe);
        ui->txtScriptEditor->setPlainText(noTag);  wait(200);
        m_mw->onRunCurrentScript();  wait(800);
        checkBackground(QStringLiteral("Run dello script senza il tag"), QStringLiteral(""));
        if (selectTexture(QStringLiteral("textures/Images/14.png")))
            checkBackground(QStringLiteral("immagine dalla Library"), QStringLiteral("14.png"));
        setScriptMode(MainWindow::ScriptModeSurface);
        click(ui->radioSurface);
        checkBackground(QStringLiteral("ritorno a Surface"), QStringLiteral("14.png"));
    }
    // FORMA DELLO SFONDO (Fixed/Sphere/Cylinder/Cube): solo col bersaglio
    // Background e la texture di sfondo accesa.
    if (loadRecord(QStringLiteral("records/Rotations/Parametric/Surfaces/Equations/Non-orientables/Boy Surface.json"))) {
        click(ui->radioBackground);
        if (ui->chkBoxTexture->isChecked()) click(ui->chkBoxTexture);
        check(!ui->radioBgSphere->isEnabled(),
              QStringLiteral("Background, texture di sfondo spenta -> forma dello sfondo spenta"));
        click(ui->chkBoxTexture);
        check(ui->radioBgSphere->isEnabled(),
              QStringLiteral("Background, texture di sfondo accesa -> forma dello sfondo accesa"));
        click(ui->radioSurface);
        check(!ui->radioBgSphere->isEnabled(),
              QStringLiteral("di nuovo Surface -> forma dello sfondo spenta"));
    }

    // Texture Ray Marching scelta come SFONDO: incompatibile, un avviso (il
    // popup si chiude da solo) e lo sfondo resta com'era; la superficie non si
    // tocca.
    if (loadRecord(QStringLiteral("records/Rotations/Parametric/Surfaces/Equations/Non-orientables/Boy Surface.json"))) {
        click(ui->radioBackground);
        if (selectTexture(QStringLiteral("textures/Images/14.png")))
            checkBackground(QStringLiteral("immagine di sfondo dalla Library"), QStringLiteral("14.png"));
        const int closedBg = m_popupsClosed;
        if (selectTexture(QStringLiteral("textures/Ray Marching/Fractal Noise FBm.json"))) {
            checkBackground(QStringLiteral("texture Ray Marching come sfondo (rifiutata, sfondo invariato)"),
                            QStringLiteral("14.png"));
            check(m_popupsClosed == closedBg + 1,
                  QStringLiteral("texture Ray Marching come sfondo -> un avviso (%1)").arg(m_popupsClosed - closedBg));
        }
        click(ui->radioSurface);
        checkSurfaceImage(QStringLiteral("la superficie dopo la texture incompatibile sullo sfondo"),
                          QStringLiteral("2k_venus_surface.jpg"));
    }

    // ---------------------------------------------------------------------
    // COMANDI DELLA SUPERFICIE col bersaglio Background: spenti fino al ritorno
    // su Surface, senza perdere le regole proprie (wireframe, Ray Marching).
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Comandi della superficie in Background =="));
    if (loadRecord(QString::fromLatin1(kParametricRecord))) {
        if (!ui->radioSurface->isChecked()) click(ui->radioSurface);
        checkSurfaceControls(QStringLiteral("parametrico, Surface"));
        click(ui->radioBackground); checkSurfaceControls(QStringLiteral("Background"));
        click(ui->radioSurface);    checkSurfaceControls(QStringLiteral("di nuovo Surface"));
        click(ui->radioWF);         checkSurfaceControls(QStringLiteral("Wireframe"));
        click(ui->radioBackground); checkSurfaceControls(QStringLiteral("Background dal wireframe"));
        click(ui->radioSurface);    checkSurfaceControls(QStringLiteral("Surface, ancora in wireframe"));
        click(ui->radioBasic);      checkSurfaceControls(QStringLiteral("Base"));
        // Border: comandi della superficie accesi, spessore regolabile; il
        // passaggio da e verso Background riporta il bersaglio giusto.
        click(ui->radioBorder);     checkSurfaceControls(QStringLiteral("Border"));
        click(ui->radioBackground); checkSurfaceControls(QStringLiteral("Background dal Border"));
        click(ui->radioBorder);     checkSurfaceControls(QStringLiteral("Border dal Background"));
        click(ui->radioSurface);    checkSurfaceControls(QStringLiteral("Surface dal Border"));
    }
    if (loadRecord(QString::fromLatin1(kImplicitRecord))) {
        if (!ui->radioSurface->isChecked()) click(ui->radioSurface);
        checkSurfaceControls(QStringLiteral("Ray Marching, Surface"));
        click(ui->radioBackground); checkSurfaceControls(QStringLiteral("Background"));
        click(ui->radioSurface);    checkSurfaceControls(QStringLiteral("di nuovo Surface"));
    }

    // ---------------------------------------------------------------------
    // CODICE DELLA TEXTURE, Ray Marching: campo lineTexture e motore insieme.
    // Lo spegnimento prima della modifica a mano: con codice modificato il
    // checkbox chiede conferma, e il popup chiuso vale Annulla.
    const QString kSound = QStringLiteral("sounds/procedural/Alps.json");
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Codice texture: Ray Marching (%1) ==")
                       .arg(QString::fromLatin1(kImplicitRecord)));
    if (loadRecord(QString::fromLatin1(kImplicitRecord))) {
        checkTextureCode(QStringLiteral("record caricato"),
                         presetTextureCode(QString::fromLatin1(kImplicitRecord), LibraryType::Motion, false));
        // Una texture DIVERSA da quella del record (che usa gia' la FBm: quella
        // sarebbe un riclic, che non riapplica il codice).
        const QString kWaves = QStringLiteral("textures/Ray Marching/Spreading Waves.json");
        if (selectTexture(kWaves))
            checkTextureCode(QStringLiteral("Spreading Waves dalla Library"),
                             presetTextureCode(kWaves, LibraryType::Texture, false));
        if (selectTexture(QStringLiteral("textures/Images/14.png")))
            checkTextureCode(QStringLiteral("immagine dalla Library"));
        click(ui->chkBoxTexture);   checkTextureCode(QStringLiteral("texture spenta"), QStringLiteral(""));
        click(ui->chkBoxTexture);   checkTextureCode(QStringLiteral("texture riaccesa (default)"));
        if (selectSound(kSound))
            checkTextureCode(QStringLiteral("suono dalla Library"));
        const QString edited = QStringLiteral(
            "textureCol = mix(ubuf.u_col1, ubuf.u_col2, 0.5 + 0.5 * sin(pModel.x * 8.0));");
        ui->lineTexture->setPlainText(edited);  wait(200);
        checkTextureCode(QStringLiteral("campo modificato a mano"), edited, /*pendingEdit=*/true);
        m_mw->onStartClicked();  wait(800);
        checkTextureCode(QStringLiteral("Run dopo la modifica"), edited);
    }
    if (loadRecord(QString::fromLatin1(kParametricRecord)))
        checkTextureCode(QStringLiteral("poi un record parametrico"),
                         presetTextureCode(QString::fromLatin1(kParametricRecord), LibraryType::Motion, true));
    if (loadRecord(kTunnel))
        checkTextureCode(QStringLiteral("poi Torus Tunnel"),
                         presetTextureCode(kTunnel, LibraryType::Motion, false));

    // ---------------------------------------------------------------------
    // CODICE DELLA TEXTURE, parametrico: lo script del dock Script. Il Save
    // scrive l'intenzione (l'editor, anche non eseguito) qualunque modulo il
    // dock stia mostrando.
    const QString kMandelbrot = QStringLiteral("textures/Procedurals/Fractals/Mandelbrot.json");
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Codice texture: parametrico (%1) ==")
                       .arg(QString::fromLatin1(kParametricRecord)));
    if (loadRecord(QString::fromLatin1(kParametricRecord))) {
        const QString recordCode =
            presetTextureCode(QString::fromLatin1(kParametricRecord), LibraryType::Motion, true);
        checkTextureCode(QStringLiteral("record caricato"), recordCode);
        setScriptMode(MainWindow::ScriptModeTexture);
        checkTextureCode(QStringLiteral("dock Script sulla texture"), recordCode);
        const QString mandelbrot = presetTextureCode(kMandelbrot, LibraryType::Texture, true);
        if (selectTexture(kMandelbrot))
            checkTextureCode(QStringLiteral("Mandelbrot dalla Library"), mandelbrot);
        if (selectTexture(QStringLiteral("textures/Images/14.png")))
            checkTextureCode(QStringLiteral("immagine dalla Library"), QStringLiteral(""));
        if (selectTexture(kMandelbrot))
            checkTextureCode(QStringLiteral("Mandelbrot sopra l'immagine"), mandelbrot);
        click(ui->chkBoxTexture);   checkTextureCode(QStringLiteral("texture spenta"), QStringLiteral(""));
        click(ui->chkBoxTexture);   checkTextureCode(QStringLiteral("texture riaccesa (default)"), QStringLiteral(""));
        if (selectTexture(kMandelbrot))
            checkTextureCode(QStringLiteral("di nuovo Mandelbrot"), mandelbrot);
        const QString edited = QStringLiteral("vec2 g = floor(vec2(u, v) * 4.0);\n"
                                              "float c = mod(g.x + g.y, 2.0);\n"
                                              "return mix(u_col2, u_col1, c);");
        ui->txtScriptEditor->setPlainText(edited);  wait(200);
        checkTextureCode(QStringLiteral("script modificato a mano"), edited, /*pendingEdit=*/true);
        setScriptMode(MainWindow::ScriptModeSound);
        checkTextureCode(QStringLiteral("dock Script passato al suono"), edited, true);
        // Il suono non applica la texture: ne' il Run Sound ne' un suono della
        // Library devono far risultare applicato lo script in sospeso.
        m_mw->onRunCurrentScript();  wait(400);
        check(m_mw->m_audioController && m_mw->m_audioController->isPlaying(),
              QStringLiteral("Run Sound -> suona"));
        if (m_mw->m_audioController) m_mw->m_audioController->stopAll();
        checkTextureCode(QStringLiteral("Run Sound con lo script in sospeso"), edited, true);
        if (selectSound(kSound))
            checkTextureCode(QStringLiteral("suono dalla Library con lo script in sospeso"), edited, true);
        setScriptMode(MainWindow::ScriptModeTexture);
        checkTextureCode(QStringLiteral("di nuovo sulla texture"), edited, true);
        m_mw->onRunCurrentScript();  wait(800);
        checkTextureCode(QStringLiteral("Run dello script"), edited);
        if (selectSound(kSound))
            checkTextureCode(QStringLiteral("suono dalla Library"), edited);
        // Suono scritto a mano nel dock Sound, GLSL senza marcatori: suona, e il
        // Save lo scrive dentro il suo blocco, non in mezzo alla texture.
        setScriptMode(MainWindow::ScriptModeSound);
        ui->txtScriptEditor->setPlainText(QStringLiteral(
            "vec2 mainSound(int samp, float time) {\n"
            "    return vec2(0.1 * sin(6.2831853 * 440.0 * time));\n"
            "}"));
        wait(200);
        m_mw->onRunCurrentScript();  wait(600);
        check(m_mw->m_audioController && m_mw->m_audioController->isPlaying(),
              QStringLiteral("suono GLSL scritto a mano -> suona"));
        if (m_mw->m_audioController) m_mw->m_audioController->stopAll();
        checkTextureCode(QStringLiteral("suono GLSL scritto a mano"), edited);
        setScriptMode(MainWindow::ScriptModeSurface);
        checkTextureCode(QStringLiteral("dock Script sulla superficie"), edited);
    }
    if (loadRecord(QString::fromLatin1(kImplicitRecord)))
        checkTextureCode(QStringLiteral("poi un record Ray Marching"),
                         presetTextureCode(QString::fromLatin1(kImplicitRecord), LibraryType::Motion, false));

    // ---------------------------------------------------------------------
    // AUDIO: la scena ha UN brano. Un record che lo porta in due slot del file
    // (texture e sfondo: i Save vecchi lo scrivevano in entrambi) lo suona e lo
    // risalva una volta sola.
    const QString kTwiceSound = QStringLiteral("records/Rotations/Parametric/Surfaces/Geodesic Flows/Black Holes/Kerr.json");
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Audio: un solo brano (%1) ==").arg(kTwiceSound));
    if (loadRecord(kTwiceSound)) {
        static const QRegularExpression beginRe(R"(^\s*//\s*SOUND_BEGIN\s*$)",
                                                QRegularExpression::MultilineOption);
        auto blocks = [](const QString &c) {
            int n = 0;
            auto it = beginRe.globalMatch(c);
            while (it.hasNext()) { it.next(); ++n; }
            return n;
        };
        const LibraryItem saved = captureSave();
        const int inScene = blocks(m_mw->soundCode());
        const int inTex = blocks(saved.textureCode);
        const int inBg = blocks(saved.bgTextureCode);
        check(inScene == 1, QStringLiteral("record caricato -> un blocco audio nella scena (sono %1)")
                                .arg(inScene));
        check(inTex + inBg == 1,
              QStringLiteral("record caricato -> un blocco audio nel Save (texture %1, sfondo %2)")
                  .arg(inTex).arg(inBg));
        if (m_mw->m_audioController) m_mw->m_audioController->stopAll();
    }

    // ---------------------------------------------------------------------
    // CODICE APPLICATO E MOTORE, parametrico: uno script che non compila non
    // diventa "applicato", e a texture spenta il motore non tiene il codice di
    // prima.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Codice texture: applicato e motore (%1) ==")
                       .arg(QString::fromLatin1(kParametricRecord)));
    if (loadRecord(QString::fromLatin1(kParametricRecord))) {
        setScriptMode(MainWindow::ScriptModeTexture);
        if (selectTexture(kMandelbrot))
            checkTextureCode(QStringLiteral("Mandelbrot dalla Library"),
                             presetTextureCode(kMandelbrot, LibraryType::Texture, true));
        const QString broken = QStringLiteral("return mix(u_col1, u_col2, questo_non_esiste);");
        ui->txtScriptEditor->setPlainText(broken);  wait(200);
        m_mw->onRunCurrentScript();  wait(800);
        checkTextureCode(QStringLiteral("Run di uno script che non compila"), broken, /*pendingEdit=*/true);
        setScriptMode(MainWindow::ScriptModeSurface);
        checkTextureCode(QStringLiteral("dock Script sulla superficie"), broken, true);
        pressNew();
        checkTextureCode(QStringLiteral("tasto NEW"), QStringLiteral(""));
    }
    if (loadRecord(QString::fromLatin1(kParametricRecord))
        && loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json")))
        checkTextureCode(QStringLiteral("record con texture, poi una superficie"), QStringLiteral(""));
    // Ambito Mesh col dock Script sulla texture: l'editor mostra lo script della
    // FASCIA. Il Run delle equazioni non deve farlo diventare la texture di
    // superficie (sospetto annotato il 2026-08-03, mai riprodotto prima).
    if (loadRecord(QString::fromLatin1(kMultiMeshRecord))) {
        // La texture di SUPERFICIE resta quella del record, qualunque cosa si
        // faccia sulla fascia.
        const QString globalCode =
            presetTextureCode(QString::fromLatin1(kMultiMeshRecord), LibraryType::Motion, true);
        if (!ui->radioMeshOne->isChecked()) click(ui->radioMeshOne);
        ui->spinMeshSel->setValue(1);  wait(300);
        if (selectTexture(QStringLiteral("textures/Procedurals/Materials/Porous Bone.json")))
            checkTextureCode(QStringLiteral("multi-mesh, fascia 1: Porous Bone dalla Library"), globalCode);
        setScriptMode(MainWindow::ScriptModeTexture);
        checkTextureCode(QStringLiteral("dock Script sulla texture della fascia"), globalCode);
        m_mw->onStartClicked();  wait(800);
        checkTextureCode(QStringLiteral("Run delle equazioni con la fascia selezionata"), globalCode);
        m_mw->onRunCurrentScript();  wait(800);
        checkTextureCode(QStringLiteral("Run dello script della fascia"), globalCode);
        setScriptMode(MainWindow::ScriptModeSurface);
        click(ui->radioMeshAll);
        checkTextureCode(QStringLiteral("ritorno ad All"), globalCode);
        // La scacchiera di default usa u_col1/u_col2: i picker Colore servono.
        // Il Run dello script di una FASCIA non deve cambiarlo (il flag "codice
        // custom" della texture globale si sporcava col codice della fascia).
        m_discardOnPrompt = true;
        click(ui->chkBoxTexture);  click(ui->chkBoxTexture);
        m_discardOnPrompt = false;
        checkTextureCode(QStringLiteral("All: texture spenta e riaccesa (default)"), QStringLiteral(""));
        check(m_mw->activeTextureUsesColors() && ui->radioTexColor1->isEnabled(),
              QStringLiteral("All: scacchiera di default -> picker Colore accesi"));
        click(ui->radioMeshOne);
        ui->spinMeshSel->setValue(1);  wait(300);
        setScriptMode(MainWindow::ScriptModeTexture);
        m_mw->onRunCurrentScript();  wait(800);
        setScriptMode(MainWindow::ScriptModeSurface);
        click(ui->radioMeshAll);
        checkTextureCode(QStringLiteral("Run sulla fascia, poi All"), QStringLiteral(""));
        check(m_mw->activeTextureUsesColors() && ui->radioTexColor1->isEnabled(),
              QStringLiteral("dopo il Run sulla fascia -> picker Colore ancora accesi"));
    }

    // ---------------------------------------------------------------------
    // IMMAGINE DELLA TEXTURE DI SUPERFICIE: quella in GPU e' quella che dice lo
    // script e che scriverebbe il Save.
    auto presetImage = [this](const QString &rel) {
        static const QRegularExpression re(QStringLiteral(R"(^\s*//IMG:\s*(.*)$)"),
                                           QRegularExpression::MultilineOption);
        LibraryManager lm;
        const QRegularExpressionMatch m =
            re.match(lm.parseJson(m_root + QLatin1Char('/') + rel, LibraryType::Motion).textureCode);
        return m.hasMatch() ? QFileInfo(m.captured(1).trimmed()).fileName() : QString();
    };
    const QString kImageOnly   = QStringLiteral("records/Rotations/Parametric/Surfaces/Equations/H3/Enneper.json");
    const QString kImageScript = QStringLiteral("records/Rotations/Parametric/Surfaces/Equations/Non-orientables/Boy Surface.json");
    const QString kRmImage     = QStringLiteral("records/Paths/Implicit/3D/Schwarz P Circuit.json");
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Immagine della texture di superficie: parametrico =="));
    if (loadRecord(kImageOnly))
        checkSurfaceImage(QStringLiteral("record con la sola immagine"), presetImage(kImageOnly));
    if (loadRecord(kImageScript)) {
        checkSurfaceImage(QStringLiteral("record con immagine e script"), presetImage(kImageScript));
        setScriptMode(MainWindow::ScriptModeTexture);
        if (selectTexture(QStringLiteral("textures/Images/14.png")))
            checkSurfaceImage(QStringLiteral("immagine dalla Library"), QStringLiteral("14.png"));
        setScriptMode(MainWindow::ScriptModeSound);
        checkSurfaceImage(QStringLiteral("dock Script passato al suono"), QStringLiteral("14.png"));
        setScriptMode(MainWindow::ScriptModeTexture);
        checkSurfaceImage(QStringLiteral("di nuovo sulla texture"), QStringLiteral("14.png"));
        if (selectTexture(kMandelbrot))
            checkSurfaceImage(QStringLiteral("Mandelbrot sopra l'immagine"), QStringLiteral("14.png"));
        click(ui->chkBoxTexture);   checkSurfaceImage(QStringLiteral("texture spenta"), QStringLiteral(""));
        click(ui->chkBoxTexture);   checkSurfaceImage(QStringLiteral("texture riaccesa (default)"), QStringLiteral(""));
        if (selectTexture(QStringLiteral("textures/Images/15.png")))
            checkSurfaceImage(QStringLiteral("altra immagine dalla Library"), QStringLiteral("15.png"));
        // Scelta col dock Script su un altro modulo: lo slot dello script deve
        // dire l'immagine come l'editor l'avrebbe detta.
        setScriptMode(MainWindow::ScriptModeSurface);
        if (selectTexture(QStringLiteral("textures/Images/14.png")))
            checkSurfaceImage(QStringLiteral("immagine scelta col dock sulla superficie"), QStringLiteral("14.png"));
        setScriptMode(MainWindow::ScriptModeTexture);
        checkSurfaceImage(QStringLiteral("dock Script sulla texture"), QStringLiteral("14.png"));
        setScriptMode(MainWindow::ScriptModeSurface);
    }
    if (loadRecord(QString::fromLatin1(kParametricRecord)))
        checkSurfaceImage(QStringLiteral("poi un record senza immagine"), QStringLiteral(""));
    if (loadRecord(kImageScript)) {
        // Il riclic sulla stessa procedurale scarta l'immagine della superficie:
        // riguarda la SUPERFICIE, non lo sfondo.
        const QString kPlasma = QStringLiteral("textures/Procedurals/Plasma.json");
        click(ui->radioBackground);
        if (selectTexture(kPlasma) && selectTexture(kPlasma))
            checkSurfaceImage(QStringLiteral("sfondo: stessa procedurale ricliccata"), presetImage(kImageScript));
        // La stessa voce scelta di nuovo SENZA essere riconosciuta come attiva
        // (sfondo spento nel frattempo): qui il vecchio codice toglieva dal Save
        // l'immagine della superficie.
        click(ui->chkBoxTexture);
        if (selectTexture(kPlasma))
            checkSurfaceImage(QStringLiteral("sfondo spento e stessa procedurale scelta di nuovo"), presetImage(kImageScript));
        click(ui->radioSurface);
        checkSurfaceImage(QStringLiteral("ritorno a Surface"), presetImage(kImageScript));
        pressNew();
        checkSurfaceImage(QStringLiteral("tasto NEW"), QStringLiteral(""));
    }
    if (loadRecord(kImageScript)) {
        if (selectTexture(kMandelbrot))
            checkSurfaceImage(QStringLiteral("Mandelbrot sopra l'immagine del record"), presetImage(kImageScript));
        // Riclic sulla texture gia' attiva: riparte l'orologio, tornano colori e
        // inquadratura del preset, l'immagine resta.
        if (selectTexture(kMandelbrot))
            checkSurfaceImage(QStringLiteral("Mandelbrot ricliccato: l'immagine resta"), presetImage(kImageScript));
    }

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Immagine della texture di superficie: Ray Marching (%1) ==").arg(kRmImage));
    if (loadRecord(kRmImage)) {
        checkSurfaceImage(QStringLiteral("record con immagine"), presetImage(kRmImage));
        if (selectTexture(QStringLiteral("textures/Images/15.png")))
            checkSurfaceImage(QStringLiteral("immagine dalla Library"), QStringLiteral("15.png"));
        if (selectTexture(kFbm))
            checkSurfaceImage(QStringLiteral("texture procedurale dalla Library"), QStringLiteral(""));
        if (selectTexture(QStringLiteral("textures/Images/14.png")))
            checkSurfaceImage(QStringLiteral("di nuovo un'immagine"), QStringLiteral("14.png"));
        click(ui->chkBoxTexture);   checkSurfaceImage(QStringLiteral("texture spenta"), QStringLiteral(""));
        click(ui->chkBoxTexture);   checkSurfaceImage(QStringLiteral("texture riaccesa (default)"), QStringLiteral(""));
    }
    if (loadRecord(QString::fromLatin1(kImplicitRecord)))
        checkSurfaceImage(QStringLiteral("poi un record RM senza immagine"), QStringLiteral(""));

    // ---------------------------------------------------------------------
    // COSTANTI A..F/S: campo, slider, motore e Save dicono lo stesso valore.
    using KV = QMap<QString, double>;
    const QString kPlasmaTex = QStringLiteral("textures/Procedurals/Plasma.json");
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Costanti: parametrico (%1) ==").arg(QString::fromLatin1(kParametricRecord)));
    if (loadRecord(QString::fromLatin1(kParametricRecord))) {
        checkConstants(QStringLiteral("record caricato"), KV{ { "A", 3.22 }, { "B", 0.21 } });
        setConstantBySlider(QStringLiteral("A"), 2.5);
        checkConstants(QStringLiteral("A dallo slider"), KV{ { "A", 2.5 }, { "B", 0.21 } });
        setConstantByField(QStringLiteral("B"), QStringLiteral("0.4"));
        checkConstants(QStringLiteral("B dal campo"), KV{ { "A", 2.5 }, { "B", 0.4 } });
        setConstantByField(QStringLiteral("B"), QStringLiteral("A/10"));
        checkConstants(QStringLiteral("B = A/10 (cascata)"), KV{ { "A", 2.5 }, { "B", 0.25 } });
        setConstantBySlider(QStringLiteral("A"), 3.0);
        checkConstants(QStringLiteral("A dallo slider, B la segue"), KV{ { "A", 3.0 }, { "B", 0.3 } });
        setConstantByField(QStringLiteral("B"), QStringLiteral("0.21"));
        if (selectTexture(kMandelbrot))
            checkConstants(QStringLiteral("Mandelbrot dalla Library (usa F)"), KV{ { "A", 3.0 }, { "B", 0.21 } });
        setConstantBySlider(QStringLiteral("F"), 2.0);
        checkConstants(QStringLiteral("F dallo slider"), KV{ { "F", 2.0 } });
        if (selectTexture(kPlasmaTex))
            checkConstants(QStringLiteral("poi una texture che non usa F"), KV{ { "A", 3.0 }, { "F", 1.0 } });
        click(ui->radioBackground);
        if (selectTexture(kMandelbrot))
            checkConstants(QStringLiteral("Mandelbrot come sfondo (usa F)"));
        setConstantBySlider(QStringLiteral("F"), 1.5);
        checkConstants(QStringLiteral("F dallo slider, per lo sfondo"), KV{ { "F", 1.5 } });
        click(ui->radioSurface);
        checkConstants(QStringLiteral("ritorno a Surface"), KV{ { "A", 3.0 }, { "F", 1.5 } });
        pressNew();
        checkConstants(QStringLiteral("tasto NEW"));
    }
    // Una costante che CADE IN DISUSO torna al valore neutro, e il motore lo sa.
    if (loadRecord(QString::fromLatin1(kParametricRecord))) {
        if (selectTexture(kMandelbrot)) {
            setConstantBySlider(QStringLiteral("F"), 2.0);
            checkConstants(QStringLiteral("Mandelbrot con F = 2"), KV{ { "F", 2.0 } });
            m_discardOnPrompt = true;
            click(ui->chkBoxTexture);
            m_discardOnPrompt = false;
            checkConstants(QStringLiteral("texture spenta: F non serve piu'"), KV{ { "F", 1.0 } });
        }
        // Equazioni riscritte senza B (come digitando nei campi), poi Run.
        ui->lineX->setPlainText(QStringLiteral("A * cos(u)"));
        ui->lineY->setPlainText(QStringLiteral("A * sin(u)"));
        ui->lineZ->setPlainText(QStringLiteral("v"));
        wait(400);
        // Prima del Run a schermo c'e' ancora la superficie che usa B: B resta
        // accesa col suo valore.
        checkConstants(QStringLiteral("equazioni riscritte senza B, prima del Run"),
                       KV{ { "A", 3.22 }, { "B", 0.21 } });
        // B rimessa nell'equazione PRIMA del Run: il suo valore non deve essersi perso.
        ui->lineZ->setPlainText(QStringLiteral("B * v"));
        wait(400);
        checkConstants(QStringLiteral("B rimessa nell'equazione prima del Run"), KV{ { "A", 3.22 }, { "B", 0.21 } });
        // Il tasto Run del dock Equations (non la funzione chiamata a mano: e' il
        // tasto, come l'Invio, ad aggiornare lo snapshot dell'ultimo Run).
        check(ui->btnRunParametric->isEnabled(), QStringLiteral("equazioni modificate -> tasto Run acceso"));
        click(ui->btnRunParametric);  wait(800);
        checkConstants(QStringLiteral("Run"), KV{ { "A", 3.22 }, { "B", 0.21 } });
        // Tolta di nuovo, e questa volta col Run: ora B non serve davvero piu'.
        ui->lineZ->setPlainText(QStringLiteral("v"));
        wait(400);
        click(ui->btnRunParametric);  wait(800);
        checkConstants(QStringLiteral("B tolta e Run: torna neutra"), KV{ { "A", 3.22 }, { "B", 1.0 } });
    }
    // CASCATA: B = A/10, poi equazioni che usano solo B. A resta in uso tramite
    // B: non deve tornare a 1 al Run (cambierebbe B, e la superficie).
    if (loadRecord(QString::fromLatin1(kParametricRecord))) {
        setConstantByField(QStringLiteral("B"), QStringLiteral("A/10"));
        checkConstants(QStringLiteral("B = A/10"), KV{ { "A", 3.22 }, { "B", 0.322 } });
        ui->lineX->setPlainText(QStringLiteral("(1 + B * cos(v)) * cos(u)"));
        ui->lineY->setPlainText(QStringLiteral("(1 + B * cos(v)) * sin(u)"));
        ui->lineZ->setPlainText(QStringLiteral("B * sin(v)"));
        wait(400);
        checkConstants(QStringLiteral("equazioni con la sola B, prima del Run"), KV{ { "A", 3.22 }, { "B", 0.322 } });
        click(ui->btnRunParametric);  wait(800);
        // A non compare piu' nelle equazioni, ma B = A/10 la usa: resta in uso.
        checkConstants(QStringLiteral("Run: A resta in uso tramite B = A/10"), KV{ { "A", 3.22 }, { "B", 0.322 } });
        check(ui->lineA->isEnabled(), QStringLiteral("A accesa (la usa B)"));
        setConstantBySlider(QStringLiteral("A"), 2.0);
        checkConstants(QStringLiteral("A dallo slider, B la segue"), KV{ { "A", 2.0 }, { "B", 0.2 } });
    }
    // Texture con costanti su una FASCIA (Ergosphere Band usa A e B).
    if (loadRecord(QString::fromLatin1(kMultiMeshRecord))) {
        checkConstants(QStringLiteral("multi-mesh caricato"));
        if (!ui->radioMeshOne->isChecked()) click(ui->radioMeshOne);
        ui->spinMeshSel->setValue(1);  wait(300);
        if (selectTexture(QStringLiteral("textures/Procedurals/Static Holography.json")))
            checkConstants(QStringLiteral("fascia 1: Static Holography (usa F)"));
        setConstantBySlider(QStringLiteral("F"), 2.0);
        checkConstants(QStringLiteral("F dallo slider, per la fascia"), KV{ { "F", 2.0 } });
        click(ui->radioMeshAll);
        checkConstants(QStringLiteral("ritorno ad All"), KV{ { "F", 2.0 } });
    }
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Costanti: Ray Marching (%1) ==").arg(kTunnel));
    if (loadRecord(kTunnel)) {
        checkConstants(QStringLiteral("record caricato"),
                       KV{ { "A", 5 }, { "B", 1.54 }, { "D", 4.02 }, { "F", 0.52 }, { "S", 0.2 } });
        setConstantBySlider(QStringLiteral("A"), 3.4);
        checkConstants(QStringLiteral("A discreta: al rilascio scatta all'intero"), KV{ { "A", 3 } });
        setConstantByField(QStringLiteral("D"), QStringLiteral("2.5"));
        checkConstants(QStringLiteral("D dal campo"), KV{ { "A", 3 }, { "D", 2.5 } });
    }
    if (loadRecord(QString::fromLatin1(kParametricRecord)))
        checkConstants(QStringLiteral("poi il record parametrico"), KV{ { "A", 3.22 }, { "B", 0.21 } });
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json")))
        checkConstants(QStringLiteral("poi una superficie"));
    if (loadRecord(kTunnel))
        checkConstants(QStringLiteral("di nuovo il record Ray Marching"),
                       KV{ { "A", 5 }, { "B", 1.54 }, { "D", 4.02 }, { "F", 0.52 }, { "S", 0.2 } });

    // ---------------------------------------------------------------------
    // COSTANTI DISCRETE E MINIMI (direttive "B := int(1,6);", "A := min(1.0);"
    // dello script): valgono per la scena che le dichiara, non per quella dopo.
    const QString kLabyrinth = QStringLiteral("records/Paths/Parametric/Surfaces/Solid Wireframes/Clifford Labyrinth.json");
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Costanti discrete e minimi (%1) ==").arg(kLabyrinth));
    if (loadRecord(kLabyrinth)) {
        checkConstants(QStringLiteral("record caricato"), KV{ { "A", 2.42 }, { "B", 3 } });
        setConstantBySlider(QStringLiteral("B"), 4.4);
        checkConstants(QStringLiteral("B discreta: 4.4 scatta a 4"), KV{ { "B", 4 } });
        setConstantBySlider(QStringLiteral("B"), 9.0);
        checkConstants(QStringLiteral("B discreta: 9 si ferma a 6"), KV{ { "B", 6 } });
        setConstantBySlider(QStringLiteral("A"), 0.5);
        checkConstants(QStringLiteral("A con minimo 1: 0.5 torna a 1"), KV{ { "A", 1.0 } });
        setConstantByField(QStringLiteral("A"), QStringLiteral("0.2"));
        checkConstants(QStringLiteral("A dal campo: 0.2 torna a 1"), KV{ { "A", 1.0 } });
        check(captureSave().discreteConstants.contains(QStringLiteral("B")),
              QStringLiteral("il Save scrive B fra le costanti discrete"));
    }
    if (loadRecord(QString::fromLatin1(kParametricRecord))) {
        setConstantBySlider(QStringLiteral("A"), 2.34);
        setConstantBySlider(QStringLiteral("B"), 0.37);
        checkConstants(QStringLiteral("poi un record senza direttive: A e B libere"),
                       KV{ { "A", 2.34 }, { "B", 0.37 } });
        check(captureSave().discreteConstants.isEmpty(),
              QStringLiteral("record senza direttive -> il Save non scrive costanti discrete"));
    }
    // Superficie con minimo (Octahedron Bands: A := min(0.3)), poi una
    // superficie a equazioni che usa A: il minimo non deve seguirla.
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Multi Meshes/Octahedron Bands.json"))) {
        setConstantBySlider(QStringLiteral("A"), 0.1);
        checkConstants(QStringLiteral("superficie con minimo 0.3: 0.1 torna a 0.3"), KV{ { "A", 0.3 } });
    }
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) {
        checkConstants(QStringLiteral("poi una superficie a equazioni"), KV{ { "A", 0.8 }, { "B", 0.3 } });
        setConstantBySlider(QStringLiteral("A"), 0.1);
        checkConstants(QStringLiteral("A libera: 0.1 resta 0.1"), KV{ { "A", 0.1 } });
    }

    // ---------------------------------------------------------------------
    // IL FILE VINCE SULLE DIRETTIVE DI VALORE DELLO SCRIPT. Una superficie da
    // script che dichiara "A := 10.0;" e "u_max := 1.0;", salvata con A e u max
    // ritoccati, si riapre coi valori salvati: le direttive valgono al Run
    // dell'utente. Prima il load le riapplicava (A dagli slider nelle
    // superfici, u max dal campo anche nei record) e il ritocco andava perso.
    {
        const QString kEnneper = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Symmetrized Double Enneper.json");
        m_lines.append(QString());
        m_lines.append(QStringLiteral("== Direttive dello script contro valori salvati (%1) ==").arg(kEnneper));
        QTemporaryDir tmp;
        // Save -> file -> stesso parser dell'albero -> load, come l'utente.
        auto reopen = [&](const LibraryItem &saved, LibraryType type) {
            const QString path = tmp.path() + QStringLiteral("/saved.json");
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
            f.write(QJsonDocument(LibraryManager::toJson(saved)).toJson());
            f.close();
            LibraryManager lm;
            const LibraryItem item = lm.parseJson(path, type);
            if (item.name.isEmpty()) return false;
            if (type == LibraryType::Surface) m_mw->applySurfaceExample(item);
            else                              m_mw->applyMotionExample(item);
            if (m_mw->m_audioController) m_mw->m_audioController->stopAll();
            wait(1500);
            return true;
        };
        auto touchUp = [&]() {
            setConstantBySlider(QStringLiteral("A"), 7.5);
            typeInField(ui->uMaxEdit, QStringLiteral("0.8"));
            pressEnter(ui->uMaxEdit);
        };
        auto checkKept = [&](const QString &how) {
            checkConstants(how + QStringLiteral(": A resta 7.5"), KV{ { "A", 7.5 }, { "B", 0.1 } });
            check(ui->uMaxEdit->text() == QLatin1String("0.8"),
                  how + QStringLiteral(": u max resta 0.8 (campo '%1')").arg(ui->uMaxEdit->text()));
        };
        if (tmp.isValid() && loadSurface(kEnneper)) {
            checkConstants(QStringLiteral("superficie da script caricata"), KV{ { "A", 10 }, { "B", 0.1 } });
            touchUp();
            check(reopen(m_mw->m_presetSerializer->captureSurfaceState(QStringLiteral("saved")),
                         LibraryType::Surface),
                  QStringLiteral("Save Surface riaperto"));
            checkKept(QStringLiteral("riaperta come superficie"));
        }
        if (tmp.isValid() && loadSurface(kEnneper)) {
            touchUp();
            m_record = QStringLiteral("saved");
            check(reopen(captureSave(), LibraryType::Motion), QStringLiteral("Save Record riaperto"));
            checkKept(QStringLiteral("riaperta come record"));
        }
        // Record da script aperto dopo uno METRICO: l'uscita dalla modalita'
        // metrica rigiudica i limiti, e su una superficie da script (X/Y/Z/P
        // vuoti) svuotava u e v. Li riscrivevano le direttive, riapplicate a
        // ogni load; ora vale il file, e i limiti devono restare.
        if (loadRecord(QStringLiteral("records/Animations/Parametric/Surfaces/Geodesic Flows/Black Holes/Wormhole.json"))
            && loadRecord(QStringLiteral("records/Paths/Parametric/Surfaces/Solid Wireframes/Clifford Labyrinth.json"))) {
            check(ui->uMaxEdit->isEnabled() && !ui->uMaxEdit->text().isEmpty()
                      && !ui->vMaxEdit->text().isEmpty(),
                  QStringLiteral("record da script dopo uno metrico: limiti u/v presenti (u max '%1', v max '%2')")
                      .arg(ui->uMaxEdit->text(), ui->vMaxEdit->text()));
        }
    }

    // ---------------------------------------------------------------------
    // COSTANTE PIU' FINE DEL PASSO DELLO SLIDER (0.01): la fonte e' il campo.
    // Chi rileggeva lo slider vedeva 0.005 come 0 -- il fattore conforme del
    // flusso geodetico "200*A" risultava nullo e il Run dava errore.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Costanti: valore piu' fine del passo dello slider =="));
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Geodesic Flows/R3/Helicoid.json"))) {
        ui->lineConform->setPlainText(QStringLiteral("200*A"));  wait(400);
        // Una costante scritta e non ancora eseguita resta BLOCCATA fino al Run
        // (deciso con l'utente il 2026-10-07): lo slider non muoverebbe nulla.
        check(!ui->aSlider->isEnabled() && !ui->lineA->isEnabled(),
              QStringLiteral("fattore conforme 200*A scritto, prima del Run: A bloccata"));
        applyEquationEdit(ui->lineConform);
        check(ui->aSlider->isEnabled() && ui->lineA->isEnabled(),
              QStringLiteral("dopo il Run: A sbloccata"));
        setConstantByField(QStringLiteral("A"), QStringLiteral("0.005"));
        checkConstants(QStringLiteral("fattore conforme 200*A, A = 0.005 dal campo"), KV{ { "A", 0.005 } });
        // Riscritto: il Run torna disponibile e rilegge le costanti.
        ui->lineConform->setPlainText(QStringLiteral("200*A"));  wait(400);
        const int popups = m_popupsClosed;
        applyEquationEdit(ui->lineConform);
        check(m_popupsClosed == popups,
              QStringLiteral("Run col fattore conforme 200*A = 1 -> nessun errore"));
        check(m_mw->m_eqApplied && m_mw->m_eqApplied->conform == QLatin1String("200*A"),
              QStringLiteral("Run col fattore conforme 200*A = 1 -> applicato"));
        checkConstants(QStringLiteral("dopo il Run"), KV{ { "A", 0.005 } });
    }
    // Lo stesso con lo script di superficie: dopo il Run il motore ha il valore
    // del campo, non quello dello slider.
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) {
        setConstantByField(QStringLiteral("A"), QStringLiteral("0.805"));
        setScriptMode(MainWindow::ScriptModeSurface);
        ui->txtScriptEditor->setPlainText(QStringLiteral(
            "return vec4((A + 0.3*cos(v))*cos(u), (A + 0.3*cos(v))*sin(u), 0.3*sin(v), 0.0);"));
        wait(200);
        const int popups = m_popupsClosed;
        m_mw->onRunCurrentScript();  wait(800);
        check(m_popupsClosed == popups && ui->glWidget->getEngine()->isScriptModeActive(),
              QStringLiteral("Run di uno script che usa A = 0.805 -> a schermo, nessun errore"));
        checkConstants(QStringLiteral("dopo il Run dello script"), KV{ { "A", 0.805 } });
    }

    // ---------------------------------------------------------------------
    // RESET DELLA SCENA (NEW, cambio di linguetta): la scena nuova non eredita
    // il bersaglio Background ne' l'inquadratura 2D della texture di prima.
    // Il checkbox, la sua etichetta e l'editor seguono il bersaglio Surface,
    // in entrambe le modalita' e da qualunque stato si parta.
    auto checkTextureReset = [this, ui](const QString &step) {
        GLWidget *gl = ui->glWidget;
        QStringList bad;
        if (m_mw->editingBackground()) bad << QStringLiteral("bersaglio ancora su Background");
        if (!editTargetProblem().isEmpty()) bad << editTargetProblem();
        if (ui->chkBoxTexture->text() != QLatin1String("Texture"))
            bad << QStringLiteral("etichetta del checkbox \"%1\"").arg(ui->chkBoxTexture->text());
        if (ui->chkBoxTexture->isChecked()) bad << QStringLiteral("checkbox acceso");
        if (m_mw->m_scene.surfaceTextureState) bad << QStringLiteral("intenzione accesa");
        if (gl->isBackgroundTextureEnabled()) bad << QStringLiteral("sfondo acceso");
        if (m_mw->m_currentScriptMode == MainWindow::ScriptModeTexture
            && !ui->txtScriptEditor->toPlainText().trimmed().isEmpty())
            bad << QStringLiteral("editor ancora pieno: ") + briefCode(ui->txtScriptEditor->toPlainText());
        if (qAbs(gl->globalTexZoom() - 1.0f) > 1e-5f || !gl->globalTexPan().isNull()
            || qAbs(gl->globalTexRotation()) > 1e-5f)
            bad << QStringLiteral("inquadratura della texture: zoom %1, pan (%2, %3), rotazione %4")
                       .arg(gl->globalTexZoom()).arg(gl->globalTexPan().x())
                       .arg(gl->globalTexPan().y()).arg(gl->globalTexRotation());
        if (qAbs(gl->backgroundZoom() - 1.0f) > 1e-5f || !gl->backgroundPan().isNull()
            || qAbs(gl->backgroundRotation()) > 1e-5f)
            bad << QStringLiteral("inquadratura dello sfondo: zoom %1, pan (%2, %3), rotazione %4")
                       .arg(gl->backgroundZoom()).arg(gl->backgroundPan().x())
                       .arg(gl->backgroundPan().y()).arg(gl->backgroundRotation());
        if (m_mw->m_textureModified)
            bad << QStringLiteral("la texture risulta ancora modificata a mano");
        check(bad.isEmpty(), step + QStringLiteral(" -> ")
                                 + (bad.isEmpty() ? QStringLiteral("bersaglio Surface, texture spenta, inquadratura al default")
                                                  : bad.join(QStringLiteral("; "))));
    };
    auto switchModeTab = [this, ui](int index) {
        m_discardOnPrompt = true;
        ui->tabModeSelector->setCurrentIndex(index);  wait(1500);
        m_discardOnPrompt = false;
    };
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Reset della scena: bersaglio e inquadratura della texture =="));
    if (loadRecord(QString::fromLatin1(kParametricRecord))) {
        check(qAbs(ui->glWidget->globalTexZoom() - 1.0f) > 0.5f,
              QStringLiteral("record caricato -> texture zoomata (zoom %1)").arg(ui->glWidget->globalTexZoom()));
        // Script della texture ritoccato a mano, poi buttato via col NEW.
        setScriptMode(MainWindow::ScriptModeTexture);
        ui->txtScriptEditor->setPlainText(ui->txtScriptEditor->toPlainText() + QStringLiteral("\n// ritocco"));
        wait(200);
        pressNew();
        checkTextureReset(QStringLiteral("tasto NEW dal bersaglio Surface"));
    }
    // Sfondo zoomato e ruotato dal record: la scena nuova riparte dal default.
    if (loadRecord(QStringLiteral("records/Rotations/Parametric/Surfaces/Equations/R3/Scherk's Second Surface.json"))) {
        check(qAbs(ui->glWidget->backgroundZoom() - 1.0f) > 0.5f,
              QStringLiteral("record caricato -> sfondo zoomato (zoom %1)").arg(ui->glWidget->backgroundZoom()));
        pressNew();
        checkTextureReset(QStringLiteral("tasto NEW dopo un record con lo sfondo zoomato"));
    }
    if (loadRecord(QStringLiteral("records/Animations/Implicit/3D/Metaball.json"))) {
        pressNew();
        checkTextureReset(QStringLiteral("Ray Marching: tasto NEW dopo un record con lo sfondo zoomato"));
    }
    if (loadRecord(QString::fromLatin1(kParametricRecord))) {
        click(ui->radioBackground);
        setScriptMode(MainWindow::ScriptModeTexture);
        selectTexture(kBgPlasma);
        pressNew();
        checkTextureReset(QStringLiteral("tasto NEW dal bersaglio Background, sfondo con script"));
        checkDirty(QStringLiteral("tasto NEW dal bersaglio Background"), false, false, false);
    }
    if (loadRecord(QString::fromLatin1(kParametricRecord))) {
        click(ui->radioBackground);
        switchModeTab(1);
        checkTextureReset(QStringLiteral("linguetta Ray Marching dal bersaglio Background"));
        switchModeTab(0);
        checkTextureReset(QStringLiteral("ritorno alla linguetta Parametric"));
    }
    if (loadRecord(QString::fromLatin1(kImplicitRecord))) {
        click(ui->radioBackground);
        pressNew();
        checkTextureReset(QStringLiteral("Ray Marching: tasto NEW dal bersaglio Background"));
    }
    if (loadRecord(QString::fromLatin1(kImplicitRecord))) {
        click(ui->radioBackground);
        switchModeTab(0);
        checkTextureReset(QStringLiteral("Ray Marching: linguetta Parametric dal bersaglio Background"));
    }
    setScriptMode(MainWindow::ScriptModeSurface);

    // ---------------------------------------------------------------------
    // CROSS SECTION: e' del preset che lo dichiara. Un record (o una superficie)
    // Ray Marching DA SCRIPT caricato dopo un Cross Section non deve restare
    // nel sotto-tab e nel ramo del motore di quello di prima.
    const QString kCrossRec  = QStringLiteral("records/Paths/Implicit/Cross Sections/T3/Morphing 3-Torus.json");
    const QString kCrossSurf = QStringLiteral("surfaces/Implicit/Cross Sections/Duocylinder.json");
    auto checkBranch = [this, ui](const QString &step, bool expectedCross) {
        const bool saved  = captureSave().usesCrossSection;
        const bool tab    = ui->subTabImplicit->currentIndex() == 1;
        const bool engine = ui->glWidget->implicitUsesCrossSection();
        QStringList bad;
        if (tab != expectedCross)
            bad << QStringLiteral("sotto-tab %1").arg(tab ? QStringLiteral("Cross Section") : QStringLiteral("3D"));
        if (engine != expectedCross)
            bad << QStringLiteral("motore sul ramo %1").arg(engine ? QStringLiteral("Cross Section") : QStringLiteral("3D"));
        if (saved != expectedCross)
            bad << QStringLiteral("il Save scriverebbe implicitUsesCrossSection %1").arg(onOff(saved));
        check(bad.isEmpty(), QStringLiteral("%1 -> ramo %2%3")
                                 .arg(step, expectedCross ? QStringLiteral("Cross Section") : QStringLiteral("3D"),
                                      bad.isEmpty() ? QString() : QStringLiteral(": ") + bad.join(QStringLiteral("; "))));
    };
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Cross Section e preset Ray Marching da script =="));
    if (loadRecord(kCrossRec))
        checkBranch(QStringLiteral("record Cross Section"), true);
    if (loadRecord(QString::fromLatin1(kImplicitRecord)))
        checkBranch(QStringLiteral("poi un record Ray Marching da script"), false);
    if (loadRecord(kCrossRec))
        checkBranch(QStringLiteral("di nuovo il record Cross Section"), true);
    if (loadSurface(QStringLiteral("surfaces/Implicit/3D/Bitorus.json")))
        checkBranch(QStringLiteral("poi una superficie Ray Marching da script"), false);
    if (loadSurface(kCrossSurf))
        checkBranch(QStringLiteral("superficie Cross Section"), true);
    if (loadRecord(kTunnel))
        checkBranch(QStringLiteral("poi un record Ray Marching da script"), false);
    if (loadSurface(kCrossSurf) && loadRecord(QString::fromLatin1(kParametricRecord))
        && loadRecord(QString::fromLatin1(kImplicitRecord)))
        checkBranch(QStringLiteral("Cross Section, parametrico, poi Ray Marching da script"), false);

    // ---------------------------------------------------------------------
    // EQUAZIONI: campi, applicato, Save. Il Run si da' col tasto del dock.
    const QString kRmEq = QStringLiteral("records/Animations/Implicit/3D/Sphere-Tori Merging.json");
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Equazioni: Ray Marching (%1) ==").arg(kRmEq));
    if (loadRecord(kRmEq)) {
        checkEquations(QStringLiteral("record caricato"));
        ui->lineEquation->setPlainText(QStringLiteral("x^2 + y^2 + z^2 = 1.5"));  wait(300);
        checkEquations(QStringLiteral("equazione 3D modificata a mano"), /*pendingEdit=*/true);
        click(ui->btnImplicit);  wait(800);
        checkEquations(QStringLiteral("Run"));
        // Limiti spaziali digitati: in sospeso fino al Run.
        typeInField(ui->lineXMin, QStringLiteral("-1"));
        typeInField(ui->lineXMax, QStringLiteral("0.5"));
        checkEquations(QStringLiteral("limiti x digitati"), /*pendingEdit=*/true);
        click(ui->btnImplicit);  wait(800);
        checkEquations(QStringLiteral("Run coi limiti"));
        // Una costante nel limite: si applica al Run e poi segue lo slider.
        typeInField(ui->lineXMax, QStringLiteral("A/2"));
        click(ui->btnImplicit);  wait(800);
        checkEquations(QStringLiteral("x max = A/2, Run"));
        setConstantBySlider(QStringLiteral("A"), 1.6);
        checkEquations(QStringLiteral("x max = A/2, slider di A a 1.6"));
        ui->subTabImplicit->setCurrentIndex(1);  wait(1000);
        checkEquations(QStringLiteral("sotto-tab Cross Section (default)"));
        ui->lineEquationCrossSection->setPlainText(QStringLiteral("x^2 + y^2 + z^2 + p^2 = 1.2"));  wait(300);
        checkEquations(QStringLiteral("equazione Cross Section modificata a mano"), true);
        click(ui->btnImplicit);  wait(800);
        checkEquations(QStringLiteral("Run"));
        ui->subTabImplicit->setCurrentIndex(0);  wait(1000);
        checkEquations(QStringLiteral("ritorno al sotto-tab 3D"));
    }
    if (loadSurface(kCrossSurf))
        checkEquations(QStringLiteral("superficie Cross Section"));
    if (loadRecord(kRmEq))
        checkEquations(QStringLiteral("poi il record 3D"));
    if (loadRecord(QString::fromLatin1(kImplicitRecord)))
        checkEquations(QStringLiteral("poi un record da script"));
    // Cambio di modalita' dopo un Cross Section in rotazione: lo stato 4D della
    // sezione non deve seguire la scena nuova.
    if (loadRecord(kCrossRec)) {
        checkEquations(QStringLiteral("record Cross Section in rotazione"));
        m_discardOnPrompt = true;
        ui->tabModeSelector->setCurrentIndex(0);  wait(1200);
        m_discardOnPrompt = false;
        checkEquations(QStringLiteral("linguetta Parametric"));
        check(qFuzzyIsNull(ui->glWidget->crossSectionP()),
              QStringLiteral("in parametrico -> nessuna traslazione del piano di sezione"));
        m_discardOnPrompt = true;
        ui->tabModeSelector->setCurrentIndex(1);  wait(1200);
        m_discardOnPrompt = false;
        // Si riapre il sotto-tab dov'era (Cross Section, con la sua default):
        // checkEquations verifica che sotto-tab, motore e Save siano d'accordo.
        checkEquations(QStringLiteral("di nuovo linguetta Ray Marching"));
    }

    // STATO 4D DEL CROSS SECTION: angoli, velocita' delle rotazioni 4D e
    // traslazione p del piano di sezione vivono nel motore e sono della sezione.
    // Nel Cross Section il Save scrive cio' che il motore mostra; nel Ray
    // Marching 3D non resta nulla ne' nel motore (un moto 4D che continua a
    // girare senza effetto) ne' nel Save.
    auto check4D = [this, ui](const QString &step, bool expectCross) {
        GLWidget *gl = ui->glWidget;
        const LibraryItem sv = captureSave();
        auto same = [](float a, float b) { return qAbs(a - b) < 1e-4f; };
        const bool moving = !same(gl->getOmegaSpeed(), 0) || !same(gl->getPhiSpeed(), 0)
                            || !same(gl->getPsiSpeed(), 0);
        QStringList bad;
        if (sv.usesCrossSection != expectCross)
            bad << QStringLiteral("il Save scriverebbe implicitUsesCrossSection %1").arg(onOff(sv.usesCrossSection));
        if (expectCross) {
            if (!same(sv.crossSectionP, gl->crossSectionP()))
                bad << QStringLiteral("p: Save %1, motore %2").arg(sv.crossSectionP).arg(gl->crossSectionP());
            if (!same(sv.speedOmega, gl->getOmegaSpeed()) || !same(sv.speedPhi, gl->getPhiSpeed())
                || !same(sv.speedPsi, gl->getPsiSpeed()))
                bad << QStringLiteral("velocita' 4D: Save %1/%2/%3, motore %4/%5/%6")
                           .arg(sv.speedOmega).arg(sv.speedPhi).arg(sv.speedPsi)
                           .arg(gl->getOmegaSpeed()).arg(gl->getPhiSpeed()).arg(gl->getPsiSpeed());
            if (!moving && (!same(sv.startOmega, gl->getOmega()) || !same(sv.startPhi, gl->getPhi())
                            || !same(sv.startPsi, gl->getPsi())))
                bad << QStringLiteral("angoli 4D: Save %1/%2/%3, motore %4/%5/%6")
                           .arg(sv.startOmega).arg(sv.startPhi).arg(sv.startPsi)
                           .arg(gl->getOmega()).arg(gl->getPhi()).arg(gl->getPsi());
        } else {
            if (!same(gl->crossSectionP(), 0))
                bad << QStringLiteral("nel motore resta la traslazione p = %1").arg(gl->crossSectionP());
            if (moving)
                bad << QStringLiteral("nel motore restano le velocita' 4D %1/%2/%3")
                           .arg(gl->getOmegaSpeed()).arg(gl->getPhiSpeed()).arg(gl->getPsiSpeed());
            // Il riposo del motore e' 0.0001, non 0 (GLWidget: posa 4D mai
            // esattamente piatta).
            auto rest = [](float a) { return qAbs(a) < 1e-3f; };
            if (!rest(gl->getOmega()) || !rest(gl->getPhi()) || !rest(gl->getPsi()))
                bad << QStringLiteral("nel motore restano gli angoli 4D %1/%2/%3")
                           .arg(gl->getOmega()).arg(gl->getPhi()).arg(gl->getPsi());
            if (!same(sv.speedOmega, 0) || !same(sv.speedPhi, 0) || !same(sv.speedPsi, 0)
                || !same(sv.startOmega, 0) || !same(sv.startPhi, 0) || !same(sv.startPsi, 0))
                bad << QStringLiteral("il Save scriverebbe stato 4D fuori dal Cross Section");
        }
        check(bad.isEmpty(), QStringLiteral("%1 -> stato 4D %2%3")
                                 .arg(step, expectCross ? QStringLiteral("della sezione") : QStringLiteral("assente"),
                                      bad.isEmpty() ? QString() : QStringLiteral(": ") + bad.join(QStringLiteral("; "))));
    };
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Stato 4D del Cross Section (%1) ==").arg(kCrossRec));
    if (loadRecord(kCrossRec)) {
        check4D(QStringLiteral("record Cross Section in rotazione"), true);
        // La sezione spostata lungo p (tasti della tastiera): e' stato da salvare.
        ui->glWidget->moveCrossSectionP(0.25f);  wait(200);
        check4D(QStringLiteral("piano di sezione spostato"), true);
        m_discardOnPrompt = true;
        ui->subTabImplicit->setCurrentIndex(0);  wait(1200);
        check4D(QStringLiteral("sotto-tab 3D"), false);
        ui->subTabImplicit->setCurrentIndex(1);  wait(1200);
        m_discardOnPrompt = false;
        check4D(QStringLiteral("di nuovo sotto-tab Cross Section (default)"), true);
    }
    if (loadRecord(kCrossRec)) {
        ui->glWidget->moveCrossSectionP(0.25f);  wait(200);
        if (loadRecord(kRmEq))
            check4D(QStringLiteral("record in rotazione, poi un record Ray Marching 3D"), false);
    }
    if (loadRecord(kCrossRec) && loadSurface(QStringLiteral("surfaces/Implicit/3D/Bitorus.json")))
        check4D(QStringLiteral("record in rotazione, poi una superficie da script"), false);
    if (loadRecord(kCrossRec) && loadSurface(QStringLiteral("surfaces/Implicit/3D/Sphere.json")))
        check4D(QStringLiteral("record in rotazione, poi una superficie a equazione"), false);
    // Una superficie e la scena vuota non hanno moto: le rotazioni 4D del
    // record di prima si fermano anche restando nel Cross Section.
    auto still4D = [ui]() {
        const GLWidget *gl = ui->glWidget;
        return qFuzzyIsNull(gl->getOmegaSpeed()) && qFuzzyIsNull(gl->getPhiSpeed())
               && qFuzzyIsNull(gl->getPsiSpeed());
    };
    if (loadRecord(kCrossRec) && loadSurface(kCrossSurf)) {
        check4D(QStringLiteral("record in rotazione, poi una superficie Cross Section"), true);
        check(still4D(), QStringLiteral("superficie Cross Section dopo il record -> rotazioni 4D ferme"));
    }
    if (loadRecord(kCrossRec)) {
        pressNew();
        check4D(QStringLiteral("record in rotazione, poi NEW"), ui->subTabImplicit->currentIndex() == 1);
        check(still4D() && qFuzzyIsNull(ui->glWidget->crossSectionP()),
              QStringLiteral("NEW -> rotazioni 4D ferme, piano di sezione a 0 (p = %1)")
                  .arg(ui->glWidget->crossSectionP()));
    }

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Equazioni: parametrico (%1) ==").arg(QString::fromLatin1(kParametricRecord)));
    if (loadRecord(QString::fromLatin1(kParametricRecord))) {
        checkEquations(QStringLiteral("record caricato"));
        ui->lineZ->setPlainText(QStringLiteral("B*v * sin(u/2 + t) + 0.1"));  wait(300);
        checkEquations(QStringLiteral("z modificata a mano"), /*pendingEdit=*/true);
        // Il record e' animato: il tasto del dock dice Stop. La modifica si
        // applica con Invio nel campo.
        applyEquationEdit(ui->lineZ);
        checkEquations(QStringLiteral("modifica applicata (Invio o Run)"));
        // Si ferma l'animazione (tasto Stop del dock), poi Invio su una COSTANTE:
        // e' un commit di servizio, riusa le equazioni applicate e non deve
        // cambiarle -- nemmeno se sono state applicate al volo durante il moto.
        if (m_mw->isEquationModuleMoving()) { click(ui->btnRunParametric);  wait(400); }
        const QString applied1 = ui->glWidget->parametricEquationsApplied();
        ui->lineA->setText(QStringLiteral("3"));
        pressEnter(ui->lineA);
        check(ui->glWidget->parametricEquationsApplied() == applied1,
              QStringLiteral("Invio su una costante -> le equazioni applicate restano quelle"));
        checkEquations(QStringLiteral("dopo l'Invio sulla costante"));
        typeInField(ui->uMaxEdit, QStringLiteral("3.14"));
        pressEnter(ui->uMaxEdit);
        checkEquations(QStringLiteral("uMax dal campo, Invio"));
        typeInField(ui->vMaxEdit, QStringLiteral("A/4"));
        pressEnter(ui->vMaxEdit);
        checkEquations(QStringLiteral("vMax = A/4, Invio"));
    }
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) {
        checkEquations(QStringLiteral("poi una superficie a equazioni"));
        // Record, poi superficie, poi Invio su una costante: le equazioni a
        // schermo devono restare quelle della superficie.
        const QString applied2 = ui->glWidget->parametricEquationsApplied();
        ui->lineA->setText(QStringLiteral("0.9"));
        pressEnter(ui->lineA);
        check(ui->glWidget->parametricEquationsApplied() == applied2,
              QStringLiteral("superficie dopo un record, Invio su una costante -> equazioni della superficie"));
        checkEquations(QStringLiteral("dopo l'Invio sulla costante"));
        // Il Run e' anche l'indicatore di completezza del dominio, e deve
        // seguire la digitazione stessa: u max vuoto -> spento, riscritto ->
        // acceso. Il gestore di textEdited legge lo stato, che Qt aggiorna
        // con textChanged DOPO: senza la scrittura anche su textEdited il
        // tasto restava indietro di un tasto.
        const QString uMax0 = ui->uMaxEdit->text();
        typeInField(ui->uMaxEdit, QString());
        check(!ui->btnRunParametric->isEnabled(), QStringLiteral("u max svuotato -> tasto Run spento"));
        typeInField(ui->uMaxEdit, QStringLiteral("A"));
        check(ui->btnRunParametric->isEnabled(), QStringLiteral("u max = A -> tasto Run acceso"));
        // Un limite confermato che cita una costante segue lo slider, come le
        // equazioni: il dominio del motore e' quello del campo rivalutato.
        pressEnter(ui->uMaxEdit);
        setConstantBySlider(QStringLiteral("A"), 2.0);
        checkEquations(QStringLiteral("u max = A, slider di A a 2"));
        typeInField(ui->uMaxEdit, uMax0);
        pressEnter(ui->uMaxEdit);
    }
    // COMPOSIZIONE scritta e non eseguita (Hyperbolic Saddle: W = C*u*cos(2*v),
    // le equazioni usano U, V, W): l'Invio su una costante non deve applicarla
    // a meta', cioe' composizione nuova sulle equazioni di prima.
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/H2xR/Hyperbolic Saddle.json"))) {
        checkEquations(QStringLiteral("superficie con composizione"));
        const QString applied3 = ui->glWidget->parametricEquationsApplied();
        ui->lineW->setPlainText(QStringLiteral("C * u * cos(3*v)"));  wait(300);
        checkEquations(QStringLiteral("composizione modificata, non eseguita"), /*pendingEdit=*/true);
        ui->lineC->setText(QStringLiteral("0.5"));
        pressEnter(ui->lineC);
        check(ui->glWidget->parametricEquationsApplied() == applied3,
              QStringLiteral("composizione in sospeso, Invio su una costante -> a schermo restano le equazioni di prima"));
        applyEquationEdit(ui->lineW);
        check(ui->glWidget->parametricEquationsApplied() != applied3,
              QStringLiteral("Run -> la composizione entra"));
        checkEquations(QStringLiteral("dopo il Run"));
    }
    // VINCOLO esplicito scritto e non eseguito (Tractricoid: w = u+v).
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/H2xR/Tractricoid.json"))) {
        checkEquations(QStringLiteral("superficie con vincolo"));
        const QString explicit0 = ui->glWidget->getEngine()->getExplicitW();
        ui->lineExplicitW->setPlainText(QStringLiteral("u-v"));  wait(300);
        ui->lineA->setText(QStringLiteral("1.2"));
        pressEnter(ui->lineA);
        check(ui->glWidget->getEngine()->getExplicitW() == explicit0,
              QStringLiteral("vincolo in sospeso, Invio su una costante -> a schermo resta il vincolo di prima"));
        applyEquationEdit(ui->lineExplicitW);
        check(ui->glWidget->getEngine()->getExplicitW() != explicit0,
              QStringLiteral("Run -> il vincolo entra"));
        checkEquations(QStringLiteral("dopo il Run"));
    }
    // FLUSSO GEODETICO: superficie, record, e poi una scena che non lo usa.
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Geodesic Flows/R3/Helicoid.json"))) {
        checkEquations(QStringLiteral("superficie con flusso geodetico"));
        // Punto iniziale riscritto e non eseguito, poi Invio su una costante:
        // il flusso a schermo resta quello di prima, e il Run serve ancora.
        const QString u0 = ui->lnU->toPlainText();
        ui->lnU->setPlainText(u0 + QStringLiteral(" + 0.1"));  wait(300);
        ui->lineA->setText(QStringLiteral("1.1"));
        pressEnter(ui->lineA);
        check(m_mw->m_eqApplied && m_mw->m_eqApplied->geoU == u0,
              QStringLiteral("flusso in sospeso, Invio su una costante -> applicato resta il punto iniziale di prima"));
        checkEquations(QStringLiteral("flusso ancora in sospeso"), /*pendingEdit=*/true);
        applyEquationEdit(ui->lnU);
        checkEquations(QStringLiteral("flusso applicato"));
    }
    if (loadRecord(QStringLiteral("records/Rotations/Parametric/Surfaces/Geodesic Flows/R3/Ruled Hyperboloid.json")))
        checkEquations(QStringLiteral("record con flusso geodetico"));
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json")))
        checkEquations(QStringLiteral("poi una superficie senza flusso"));
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Multi Meshes/S3/Hopf Tori.json")))
        checkEquations(QStringLiteral("poi una superficie da script"));
    if (loadRecord(QString::fromLatin1(kParametricRecord)))
        checkEquations(QStringLiteral("poi di nuovo il record a equazioni"));
    pressNew();
    checkEquations(QStringLiteral("tasto NEW"));

    // ---------------------------------------------------------------------
    // PATH E MOTI: viste, velocita', tasti e timer, moto attivo, FOV, path
    // applicato (vedi checkMotion).
    const QString kPath4D   = QStringLiteral("records/Paths/Parametric/Surfaces/Equations/S1xS1xS1/Coiled Coil.json");       // path 4D, vista Center
    const QString kPath3D   = QStringLiteral("records/Paths/Parametric/Surfaces/Multi Meshes/Calabi-Yau Orbit.json");  // path 3D, FOV 69, spin
    const QString kPathBoth = QStringLiteral("records/Paths/Parametric/Surfaces/Equations/S1xS1xS1/Cytherean Coil.json");    // path 4D + 3D + rotazioni
    const QString kRotRec   = QStringLiteral("records/Rotations/Parametric/Surfaces/Equations/Non-orientables/Boy Surface.json");
    const QString kTorusSurf = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json");
    SurfaceEngine *engine = ui->glWidget->getEngine();

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Moti: path 4D (%1) ==").arg(kPath4D));
    if (loadRecord(kPath4D)) {
        checkMotion(QStringLiteral("record caricato"), QStringLiteral("path4D"));
        click(ui->btnDeparture);   checkMotion(QStringLiteral("Stop del path"), QStringLiteral("none"));
        click(ui->btnDeparture);   checkMotion(QStringLiteral("Departure"), QStringLiteral("path4D"));
        click(ui->pushView);       checkMotion(QStringLiteral("vista cambiata"), QStringLiteral("path4D"));
        click(ui->pushView);       checkMotion(QStringLiteral("vista rimessa"), QStringLiteral("path4D"));
        ui->speed4DSlider->setValue(40);  wait(200);
        checkMotion(QStringLiteral("velocita' dallo slider"), QStringLiteral("path4D"));
        ui->fovSliderMain->setValue(80);  wait(200);
        checkMotion(QStringLiteral("FOV dallo slider"), QStringLiteral("path4D"));
        // Modifica al volo: il campo riscritto resta in sospeso fino all'Invio.
        const QString x0 = ui->lineX_P->text();
        typeInField(ui->lineX_P, x0 + QStringLiteral(" + 0.1"));
        checkMotion(QStringLiteral("campo X riscritto"), QStringLiteral("path4D"), /*pendingEdit=*/true);
        pressEnter(ui->lineX_P);
        checkMotion(QStringLiteral("Invio: ricompilato al volo"), QStringLiteral("path4D"));
        // Un'equazione che non compila non deve togliere il path a quello in corsa.
        const QStringList applied0 = engine->appliedPath4D();
        typeInField(ui->lineX_P, QStringLiteral("cos(qq)"));
        pressEnter(ui->lineX_P);
        check(engine->path4DCompiled() && engine->appliedPath4D() == applied0,
              QStringLiteral("Invio su un'equazione che non compila -> a schermo resta il path di prima (motore [%1])")
                  .arg(engine->appliedPath4D().join(QStringLiteral(" | "))));
        typeInField(ui->lineX_P, x0);
        pressEnter(ui->lineX_P);
        checkMotion(QStringLiteral("equazione rimessa, Invio"), QStringLiteral("path4D"));
        // Rotazioni: il tasto + cambia la velocita', GO ferma il path.
        click(ui->btnSpinPlus);    checkMotion(QStringLiteral("spin +"), QStringLiteral("path4D"));
        click(ui->btnStart_2);     checkMotion(QStringLiteral("GO"), QStringLiteral("rotation"));
        click(ui->btnDeparture);   checkMotion(QStringLiteral("Departure a rotazioni in corso"), QStringLiteral("path4D"));
        // Campi svuotati e Invio: il path si ferma.
        for (QLineEdit *l : { ui->lineX_P, ui->lineY_P, ui->lineZ_P, ui->lineP_P,
                              ui->lineAlpha_P, ui->lineBeta_P, ui->lineGamma_P })
            typeInField(l, QString());
        pressEnter(ui->lineX_P);
        checkMotion(QStringLiteral("campi svuotati, Invio"), QStringLiteral("none"));
    }

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Moti: path 3D (%1) ==").arg(kPath3D));
    if (loadRecord(kPath3D)) {
        checkMotion(QStringLiteral("record caricato"), QStringLiteral("path3D"));
        click(ui->btnDeparture3D); checkMotion(QStringLiteral("Stop del path"), QStringLiteral("none"));
        click(ui->btnDeparture3D); checkMotion(QStringLiteral("Departure"), QStringLiteral("path3D"));
        click(ui->pushView3D);     checkMotion(QStringLiteral("vista cambiata"), QStringLiteral("path3D"));
        ui->speed3DSlider->setValue(30);  wait(200);
        checkMotion(QStringLiteral("velocita' dallo slider"), QStringLiteral("path3D"));
        const QString x0 = ui->lineX_P3D->text();
        const QStringList applied0 = engine->appliedPath3D();
        typeInField(ui->lineX_P3D, QStringLiteral("cos(qq)"));
        pressEnter(ui->lineX_P3D);
        check(engine->path3DCompiled() && engine->appliedPath3D() == applied0,
              QStringLiteral("Invio su un'equazione che non compila -> a schermo resta il path di prima (motore [%1])")
                  .arg(engine->appliedPath3D().join(QStringLiteral(" | "))));
        typeInField(ui->lineX_P3D, x0);
        pressEnter(ui->lineX_P3D);
        checkMotion(QStringLiteral("equazione rimessa, Invio"), QStringLiteral("path3D"));
        click(ui->btnStart_2);     checkMotion(QStringLiteral("GO"), QStringLiteral("rotation"));
        click(ui->btnStart_2);     checkMotion(QStringLiteral("Stop delle rotazioni"), QStringLiteral("none"));
    }

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Moti: due path e rotazioni (%1) ==").arg(kPathBoth));
    if (loadRecord(kPathBoth)) {
        checkMotion(QStringLiteral("record caricato"), QStringLiteral("path4D"));
        click(ui->btnDeparture3D); checkMotion(QStringLiteral("Departure 3D a path 4D in corso"), QStringLiteral("path3D"));
        click(ui->btnDeparture);   checkMotion(QStringLiteral("Departure 4D a path 3D in corso"), QStringLiteral("path4D"));
        click(ui->btnStart_2);     checkMotion(QStringLiteral("GO a path in corso"), QStringLiteral("rotation"));
        click(ui->btnPrecessionPlus);  checkMotion(QStringLiteral("precessione +"), QStringLiteral("rotation"));
        click(ui->btnOmegaMinus);  checkMotion(QStringLiteral("omega -"), QStringLiteral("rotation"));
    }
    if (loadRecord(kRotRec)) {
        checkMotion(QStringLiteral("poi un record di sole rotazioni"), QStringLiteral("rotation"));
        click(ui->btnStart_2);     checkMotion(QStringLiteral("Stop"), QStringLiteral("none"));
        click(ui->btnStart_2);     checkMotion(QStringLiteral("GO"), QStringLiteral("rotation"));
    }
    if (loadRecord(QString::fromLatin1(kImplicitRecord)))
        checkMotion(QStringLiteral("poi un record Ray Marching"));
    if (loadRecord(kCrossRec))
        checkMotion(QStringLiteral("poi un record Cross Section"));

    // TASTO MASTER: Stop ferma il moto camera, Start fa ripartire quello di prima.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Moti: tasto master =="));
    if (loadRecord(kPath4D)) {
        click(m_mw->m_btnStart);   checkMotion(QStringLiteral("path 4D, master Stop"), QStringLiteral("none"));
        click(m_mw->m_btnStart);   checkMotion(QStringLiteral("master Start"), QStringLiteral("path4D"));
    }
    if (loadRecord(kPath3D)) {
        click(m_mw->m_btnStart);   checkMotion(QStringLiteral("path 3D, master Stop"), QStringLiteral("none"));
        click(m_mw->m_btnStart);   checkMotion(QStringLiteral("master Start"), QStringLiteral("path3D"));
    }
    if (loadRecord(kRotRec)) {
        click(m_mw->m_btnStart);   checkMotion(QStringLiteral("rotazioni, master Stop"), QStringLiteral("none"));
        click(m_mw->m_btnStart);   checkMotion(QStringLiteral("master Start"), QStringLiteral("rotation"));
    }
    // Path scritto da capo su una superficie, con una sola coordinata (basta
    // quella per il Departure): il master Start lo deve avviare come il tasto.
    if (loadSurface(kTorusSurf)) {
        typeInField(ui->lineY_P3D, QStringLiteral("2*sin(t)"));
        click(m_mw->m_btnStart);
        checkMotion(QStringLiteral("superficie, path 3D con la sola Y, master Start"), QStringLiteral("path3D"));
        click(m_mw->m_btnStart);   checkMotion(QStringLiteral("master Stop"), QStringLiteral("none"));
    }
    if (loadSurface(kTorusSurf)) {
        typeInField(ui->lineZ_P, QStringLiteral("3 + sin(t)"));
        click(m_mw->m_btnStart);
        checkMotion(QStringLiteral("superficie, path 4D con la sola Z, master Start"), QStringLiteral("path4D"));
        click(m_mw->m_btnStart);   checkMotion(QStringLiteral("master Stop"), QStringLiteral("none"));
    }
    // Il master dice STOP solo con TUTTI i moduli accendibili accesi: accende
    // tutto, spegne tutto; i singoli moduli vanno coi loro tasti. Prima bastava
    // un modulo in moto per avere STOP, e accendere il resto voleva due
    // pressioni (STOP, poi START).
    if (loadSurface(kTorusSurf)) {
        auto label = [this] { return m_mw->m_btnStart->text().toUpper(); };
        ui->lineX->setPlainText(QStringLiteral("(0.8 + 0.3*cos(v))*cos(u + t)"));  wait(300);
        click(ui->btnRunParametric);  wait(800);
        typeInField(ui->lineY_P3D, QStringLiteral("2*sin(t)"));
        check(m_mw->isEquationModuleMoving() && !m_mw->pathRunning(CameraPaths::Path3D) && label() == QLatin1String("START"),
              QStringLiteral("geometria in moto, path 3D scritto e fermo -> master START (%1)").arg(label()));
        click(m_mw->m_btnStart);  wait(600);
        check(m_mw->isEquationModuleMoving() && m_mw->pathRunning(CameraPaths::Path3D) && label() == QLatin1String("STOP"),
              QStringLiteral("master START accende il path e lascia la geometria in moto -> STOP (%1)").arg(label()));
        click(m_mw->m_btnStart);  wait(400);
        check(!m_mw->isAnythingMoving() && label() == QLatin1String("START"),
              QStringLiteral("master STOP spegne tutto -> START (%1)").arg(label()));
        click(ui->btnDeparture3D);  wait(400);
        check(m_mw->pathRunning(CameraPaths::Path3D) && !m_mw->isEquationModuleMoving() && label() == QLatin1String("START"),
              QStringLiteral("solo il path col suo tasto, geometria ferma -> master resta START (%1)").arg(label()));
        click(ui->btnDeparture3D);  wait(300);
    }

    // Dopo un record in movimento, cio' che svuota la scena non ne tiene i moti.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Moti: la scena nuova parte dai default =="));
    if (loadRecord(kPathBoth)) {
        pressNew();
        checkMotionDefaults(QStringLiteral("record con path e rotazioni, poi NEW"));
        checkMotion(QStringLiteral("dopo NEW"), QStringLiteral("none"));
    }
    if (loadRecord(kPath3D) && loadSurface(kTorusSurf)) {
        checkMotionDefaults(QStringLiteral("record con path 3D, poi una superficie"));
        checkMotion(QStringLiteral("dopo la superficie"), QStringLiteral("none"));
    }
    if (loadRecord(kPath4D)) {
        m_discardOnPrompt = true;
        ui->tabModeSelector->setCurrentIndex(1);  wait(1200);
        checkMotionDefaults(QStringLiteral("record con path 4D, poi linguetta Ray Marching"));
        checkMotion(QStringLiteral("dopo il cambio di modalita'"), QStringLiteral("none"));
        ui->tabModeSelector->setCurrentIndex(0);  wait(1200);
        m_discardOnPrompt = false;
        checkMotionDefaults(QStringLiteral("di nuovo linguetta Parametric"));
    }
    if (loadRecord(kCrossRec)) {
        m_discardOnPrompt = true;
        ui->subTabImplicit->setCurrentIndex(0);  wait(1200);
        m_discardOnPrompt = false;
        checkMotionDefaults(QStringLiteral("record Cross Section in rotazione, poi sotto-tab 3D"));
        checkMotion(QStringLiteral("dopo il cambio di sotto-tab"), QStringLiteral("none"));
    }
    if (loadRecord(kRotRec) && loadSurface(kTorusSurf)) {
        checkMotionDefaults(QStringLiteral("record di rotazioni, poi una superficie"));
        checkMotion(QStringLiteral("dopo la superficie"), QStringLiteral("none"));
    }
    pressNew();

    // ---------------------------------------------------------------------
    // LAVORO NON SALVATO: che cosa l'avviso "vuoi salvare?" difende dopo ogni
    // gesto. Regole decise con l'utente: si difende cio' che e' andato a
    // schermo (non il testo mai eseguito), il lavoro sui campi di una texture
    // o di un suono e' del loro MODULO, una texture o un suono presi dalla
    // Library cambiano la scena ma non sono lavoro del modulo, il checkbox
    // della texture mostra/nasconde e non e' lavoro, muovere la vista di una
    // scena vuota nemmeno.
    const QString kRec = QString::fromLatin1(kParametricRecord);
    auto release = [this](QSlider *sl, int v) { sl->setValue(v); emit sl->sliderReleased(); wait(300); };
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Lavoro non salvato: record parametrico (%1) ==").arg(kRec));
    if (loadRecord(kRec)) {
        checkDirty(QStringLiteral("record caricato"), false, false, false);
        ui->lineZ->setPlainText(QStringLiteral("B*v * sin(u/2 + t) + 0.2"));  wait(300);
        checkDirty(QStringLiteral("equazione riscritta, non eseguita"), false, false, false);
        applyEquationEdit(ui->lineZ);
        checkDirty(QStringLiteral("equazione applicata"), true, false, false);
    }
    if (loadRecord(kRec)) {
        checkDirty(QStringLiteral("record ricaricato"), false, false, false);
        release(ui->alphaSlider, 60);
        checkDirty(QStringLiteral("trasparenza dallo slider"), true, false, false);
    }
    if (loadRecord(kRec)) {
        emit ui->glWidget->userMovedView();  wait(200);
        checkDirty(QStringLiteral("vista mossa col mouse"), true, false, false);
    }
    if (loadRecord(kRec)) {
        click(ui->btnSpinPlus);
        checkDirty(QStringLiteral("spin +"), true, false, false);
    }
    if (loadRecord(kRec)) {
        typeInField(ui->lineA, QStringLiteral("1.3"));
        pressEnter(ui->lineA);
        checkDirty(QStringLiteral("costante dal campo"), true, false, false);
    }
    if (loadRecord(kRec)) {
        setConstantBySlider(QStringLiteral("A"), 1.4);
        checkDirty(QStringLiteral("costante dallo slider"), true, false, false);
    }
    if (loadRecord(kRec)) {
        click(ui->radioPhong->isChecked() ? ui->radioBasic : ui->radioPhong);
        checkDirty(QStringLiteral("modo di resa cambiato"), true, false, false);
    }
    if (loadRecord(kRec)) {
        click(ui->chkBoxTexture);
        checkDirty(QStringLiteral("texture nascosta col checkbox"), false, false, false);
        click(ui->chkBoxTexture);
        checkDirty(QStringLiteral("texture rimessa col checkbox"), false, false, false);
    }
    if (loadRecord(kRec)) {
        if (selectTexture(kMandelbrot))
            checkDirty(QStringLiteral("un'altra texture dalla Library"), true, false, false);
    }
    if (loadRecord(kRec)) {
        setScriptMode(MainWindow::ScriptModeTexture);
        checkDirty(QStringLiteral("dock Script sulla texture"), false, false, false);
        ui->txtScriptEditor->setPlainText(QStringLiteral("return mix(u_col2, u_col1, step(0.5, fract(u * 4.0)));"));
        wait(300);
        checkDirty(QStringLiteral("script della texture riscritto"), false, true, false);
        m_mw->onRunCurrentScript();  wait(800);
        checkDirty(QStringLiteral("script della texture eseguito"), false, true, false);
        setScriptMode(MainWindow::ScriptModeSurface);
    }
    if (loadRecord(kRec)) {
        setScriptMode(MainWindow::ScriptModeSound);
        ui->txtScriptEditor->setPlainText(QStringLiteral(
            "vec2 mainSound(int samp, float time) {\n    return vec2(0.1 * sin(6.2831853 * 330.0 * time));\n}"));
        wait(300);
        checkDirty(QStringLiteral("suono riscritto a mano"), false, false, true);
        setScriptMode(MainWindow::ScriptModeSurface);
    }
    if (loadRecord(kRec)) {
        if (selectSound(kSound)) {
            if (m_mw->m_audioController) m_mw->m_audioController->stopAll();
            checkDirty(QStringLiteral("un altro suono dalla Library"), true, false, false);
        }
    }
    if (loadRecord(kRec)) {
        typeInField(ui->lineX_P3D, QStringLiteral("3*cos(t)"));
        checkDirty(QStringLiteral("campo di un path scritto"), true, false, false);
    }
    if (loadRecord(kRec)) {
        release(ui->fovSliderMain, 70);
        checkDirty(QStringLiteral("FOV dallo slider"), true, false, false);
    }
    if (loadRecord(kRec)) {
        typeInField(ui->uMaxEdit, QStringLiteral("3.0"));
        pressEnter(ui->uMaxEdit);
        checkDirty(QStringLiteral("limite u dal campo, Invio"), true, false, false);
    }

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Lavoro non salvato: Ray Marching (%1) ==").arg(QString::fromLatin1(kImplicitRecord)));
    if (loadRecord(QString::fromLatin1(kImplicitRecord))) {
        checkDirty(QStringLiteral("record caricato"), false, false, false);
        ui->lineTexture->setPlainText(QStringLiteral(
            "textureCol = mix(ubuf.u_col1, ubuf.u_col2, 0.5 + 0.5 * sin(pModel.y * 6.0));"));
        wait(300);
        checkDirty(QStringLiteral("campo texture riscritto"), false, true, false);
    }
    if (loadRecord(kRmEq)) {
        ui->lineEquation->setPlainText(QStringLiteral("x^2 + y^2 + z^2 = 1.3"));  wait(300);
        checkDirty(QStringLiteral("equazione riscritta, non eseguita"), false, false, false);
        click(ui->btnImplicit);  wait(800);
        checkDirty(QStringLiteral("equazione eseguita"), true, false, false);
    }
    if (loadRecord(kRmEq)) {
        release(ui->stepSlider, ui->stepSlider->value() > 300 ? 200 : 400);
        checkDirty(QStringLiteral("Ray Steps dallo slider"), true, false, false);
    }

    // PER VALORE: conta lo stato, non il gesto. Riportare un comando dov'era
    // rende la scena di nuovo pulita, e un comando qualunque la sporca anche se
    // nessuno l'aveva cablato.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Lavoro non salvato: conta lo stato, non il gesto =="));
    if (loadRecord(kRec)) {
        const int a0 = ui->alphaSlider->value();
        release(ui->alphaSlider, a0 == 60 ? 50 : 60);
        checkDirty(QStringLiteral("trasparenza cambiata"), true, false, false);
        release(ui->alphaSlider, a0);
        checkDirty(QStringLiteral("trasparenza riportata dov'era"), false, false, false);
    }
    if (loadRecord(kRec)) {
        const QString z0 = ui->lineZ->toPlainText();
        ui->lineZ->setPlainText(QStringLiteral("B*v * sin(u/2 + t) + 0.2"));  wait(300);
        applyEquationEdit(ui->lineZ);
        checkDirty(QStringLiteral("equazione cambiata ed eseguita"), true, false, false);
        ui->lineZ->setPlainText(z0);  wait(300);
        applyEquationEdit(ui->lineZ);
        checkDirty(QStringLiteral("equazione rimessa com'era ed eseguita"), false, false, false);
    }
    if (loadSurface(kTorusSurf)) {
        click(ui->btnSpinPlus);
        checkDirty(QStringLiteral("spin +"), true, false, false);
        click(ui->btnSpinMinus);
        checkDirty(QStringLiteral("spin - (di nuovo a zero)"), false, false, false);
    }
    if (loadRecord(kPath3D)) {
        click(ui->pushView3D);
        checkDirty(QStringLiteral("vista del path cambiata"), true, false, false);
        click(ui->pushView3D);
        checkDirty(QStringLiteral("vista del path rimessa"), false, false, false);
        // Fermare un moto non e' qualcosa che il record salva.
        click(ui->btnDeparture3D);
        checkDirty(QStringLiteral("path fermato"), false, false, false);
    }
    if (loadRecord(kRotRec)) {
        click(ui->btnStart_2);
        checkDirty(QStringLiteral("rotazioni fermate"), false, false, false);
    }
    if (loadSurface(kTorusSurf)) {
        // Su una superficie: la texture presa dalla Library cambia la scena (il
        // record la salverebbe), il checkbox che poi la nasconde non aggiunge
        // ne' toglie nulla.
        if (selectTexture(kMandelbrot))
            checkDirty(QStringLiteral("texture dalla Library su una superficie"), true, false, false);
        click(ui->chkBoxTexture);
        checkDirty(QStringLiteral("texture nascosta col checkbox"), true, false, false);
    }
    if (loadRecord(kRec)) {
        setScriptMode(MainWindow::ScriptModeTexture);
        ui->txtScriptEditor->setPlainText(QStringLiteral("return mix(u_col2, u_col1, step(0.5, fract(v * 4.0)));"));
        wait(300);
        checkDirty(QStringLiteral("script della texture riscritto"), false, true, false);
        // Salvata come texture: il modulo e' su disco, la scena non c'entra.
        m_mw->markTextureSaved();
        checkDirty(QStringLiteral("dopo Save Texture"), false, false, false);
        setScriptMode(MainWindow::ScriptModeSurface);
        checkDirty(QStringLiteral("dock Script di nuovo sulla superficie"), false, false, false);
    }
    if (loadRecord(kRec)) {
        release(ui->lightSlider, ui->lightSlider->value() == 70 ? 60 : 70);
        setScriptMode(MainWindow::ScriptModeTexture);
        ui->txtScriptEditor->setPlainText(QStringLiteral("return mix(u_col2, u_col1, step(0.5, fract(v * 6.0)));"));
        wait(300);
        checkDirty(QStringLiteral("luce cambiata e script della texture riscritto"), true, true, false);
        // Save Surface scrive la scena, non la texture: il suo lavoro resta da salvare.
        m_mw->markSurfaceSaved();
        checkDirty(QStringLiteral("dopo Save Surface"), false, true, false);
        // Save Record scrive tutto.
        m_mw->markSceneClean();
        checkDirty(QStringLiteral("dopo Save Record"), false, false, false);
        setScriptMode(MainWindow::ScriptModeSurface);
    }
    if (loadRecord(kRec)) {
        // I moduli del dock Script: passare da uno all'altro non e' lavoro.
        setScriptMode(MainWindow::ScriptModeTexture);
        setScriptMode(MainWindow::ScriptModeSound);
        checkDirty(QStringLiteral("dock Script sul suono"), false, false, false);
        setScriptMode(MainWindow::ScriptModeSurface);
        checkDirty(QStringLiteral("dock Script sulla superficie"), false, false, false);
        wait(3000);
        checkDirty(QStringLiteral("record lasciato girare"), false, false, false);
    }

    // Gesti che scelgono su che cosa lavorare, o che fermano e riavviano: non
    // cambiano niente di cio' che il record salva.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Lavoro non salvato: gesti che non sono lavoro (%1) ==")
                       .arg(QString::fromLatin1(kMultiMeshRecord)));
    if (loadRecord(QString::fromLatin1(kMultiMeshRecord))) {
        checkDirty(QStringLiteral("record multi-mesh caricato"), false, false, false);
        click(ui->radioBackground);
        checkDirty(QStringLiteral("bersaglio Background"), false, false, false);
        click(ui->radioSurface);
        checkDirty(QStringLiteral("bersaglio Surface"), false, false, false);
        click(ui->radioMeshAll->isChecked() ? ui->radioMeshOne : ui->radioMeshAll);
        checkDirty(QStringLiteral("ambito All/Mesh cambiato"), false, false, false);
        click(ui->radioMeshOne);
        ui->spinMeshSel->setValue(ui->spinMeshSel->value() == 3 ? 2 : 3);  wait(300);
        checkDirty(QStringLiteral("un'altra fascia selezionata"), false, false, false);
        click(m_mw->m_btnStart);
        checkDirty(QStringLiteral("master Stop"), false, false, false);
        click(m_mw->m_btnStart);
        checkDirty(QStringLiteral("master Start"), false, false, false);
    }
    // Reset della vista: riporta il FOV a quello d'apertura del record, e lo
    // slider lo segue (il motore cambiava con lo slider fermo). Cambiato il FOV
    // e poi resettata la vista, la scena e' di nuovo quella del file.
    if (loadRecord(QString::fromLatin1(kMultiMeshRecord))) {
        const int fov0 = ui->fovSliderMain->value();
        m_mw->applyCameraFov(fov0 == 80 ? 60.0f : 80.0f);
        m_mw->resetView();  wait(300);
        check(ui->fovSliderMain->value() == fov0 && qAbs(ui->glWidget->cameraFov() - fov0) < 0.51f,
              QStringLiteral("Reset della vista -> FOV del record (%1) sullo slider e nel motore (slider %2, motore %3)")
                  .arg(fov0).arg(ui->fovSliderMain->value()).arg(ui->glWidget->cameraFov()));
        checkDirty(QStringLiteral("Reset della vista (FOV del record %1)").arg(fov0), false, false, false);
        checkMotion(QStringLiteral("dopo il Reset della vista"));
    }
    if (loadRecord(kPath3D)) {
        const int fov0 = ui->fovSliderMain->value();
        m_mw->resetView();  wait(300);
        check(ui->fovSliderMain->value() == fov0,
              QStringLiteral("Reset della vista a path in corsa -> il FOV del path resta (slider %1)")
                  .arg(ui->fovSliderMain->value()));
        checkDirty(QStringLiteral("Reset della vista a path in corsa"), false, false, false);
    }
    if (loadRecord(kPathBoth)) {
        click(m_mw->m_btnStart);
        click(m_mw->m_btnStart);
        checkDirty(QStringLiteral("record con path: master Stop e Start"), false, false, false);
    }
    if (loadRecord(kCrossRec)) {
        click(m_mw->m_btnStart);
        click(m_mw->m_btnStart);
        checkDirty(QStringLiteral("record Cross Section: master Stop e Start"), false, false, false);
    }

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Lavoro non salvato: superfici e scena vuota =="));
    if (loadSurface(kTorusSurf)) {
        checkDirty(QStringLiteral("superficie caricata"), false, false, false);
        click(ui->chkBoxTexture);
        checkDirty(QStringLiteral("texture accesa col checkbox"), false, false, false);
        release(ui->lightSlider, 70);
        checkDirty(QStringLiteral("luce dallo slider"), true, false, false);
    }
    if (loadSurface(kTorusSurf)) {
        // Un'equazione che da' errore non va a schermo: niente da difendere.
        ui->lineX->setPlainText(QStringLiteral("(A + B*cos(v))*cos(u"));  wait(300);
        click(ui->btnRunParametric);  wait(800);
        checkDirty(QStringLiteral("equazione con errore, Run"), false, false, false);
    }
    if (loadRecord(kRec)) {
        release(ui->alphaSlider, 55);
        checkDirty(QStringLiteral("record modificato"), true, false, false);
        pressNew();
        checkDirty(QStringLiteral("tasto NEW"), false, false, false);
        emit ui->glWidget->userMovedView();  wait(200);
        checkDirty(QStringLiteral("vista mossa a scena vuota"), false, false, false);
        ui->lineX->setPlainText(QStringLiteral("cos(u)*cos(v)"));
        ui->lineY->setPlainText(QStringLiteral("sin(u)*cos(v)"));
        ui->lineZ->setPlainText(QStringLiteral("sin(v)"));
        wait(300);
        checkDirty(QStringLiteral("equazioni scritte da capo, non eseguite"), false, false, false);
    }
    pressNew();

    // HINT: ogni legenda dice di CHI sono i suoi slider, anche da sola
    // (composedHintText): "Shape", "Texture", "Background".
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Hint: il ruolo degli slider =="));
    if (loadRecord(QStringLiteral("records/Animations/Implicit/3D/Morphing Sphere-Cube.json"))) {
        const QString h = m_mw->composedHintText();
        check(h.startsWith(QLatin1String("Shape slider A")) && h.contains(QLatin1String("\nTexture sliders\n")),
              QStringLiteral("hint di superficie e di texture -> %1").arg(QString(h).replace(QLatin1Char('\n'), QLatin1String(" / "))));
    }
    if (loadRecord(QString::fromLatin1(kImplicitRecord))) {
        const QString h = m_mw->composedHintText();
        check(h.isEmpty() || h.startsWith(QLatin1String("Shape slider")),
              QStringLiteral("hint della sola superficie -> %1").arg(QString(h).replace(QLatin1Char('\n'), QLatin1String(" / "))));
    }
    // Preset del ramo Surfaces: il suo messaggio, da solo, senza etichetta.
    if (loadSurface(QStringLiteral("surfaces/Implicit/3D/Sphere and Tori Merge.json"))) {
        const QString h = m_mw->composedHintText();
        check(h.startsWith(QLatin1String("Sliders\n")),
              QStringLiteral("hint di un preset di superficie, senza etichetta -> %1").arg(QString(h).replace(QLatin1Char('\n'), QLatin1String(" / "))));
    }
    // Un hint che dichiara il proprio ruolo resta com'e' (record di path).
    if (loadRecord(QStringLiteral("records/Paths/Parametric/Surfaces/Tubes/Clover.json"))) {
        const QString h = m_mw->composedHintText();
        check(h.startsWith(QLatin1String("Path slider A")),
              QStringLiteral("hint del path -> %1").arg(QString(h).replace(QLatin1Char('\n'), QLatin1String(" / "))));
    }
    // Una texture dalla Library mostra il SOLO suo messaggio: quello della
    // superficie ricompariva a ogni cambio di texture.
    if (loadRecord(QStringLiteral("records/Animations/Parametric/Solid Curves/Multi Curves/Lissajous Layers Wave.json"))) {
        auto overlay = [&]() {
            const QLabel *l = ui->glWidget->findChild<QLabel *>(QStringLiteral("sceneHintOverlay"));
            return (l && l->isVisible()) ? l->text() : QString();
        };
        const QString atLoad = overlay();
        selectTexture(QStringLiteral("textures/Procedurals/Linear Gradient.json"));  wait(300);
        const QString plain = overlay();
        selectTexture(QStringLiteral("textures/Procedurals/Fractals/Mandelbrot.json"));  wait(300);
        const QString hinted = overlay();
        auto flat = [](QString s) { return s.replace(QLatin1Char('\n'), QLatin1String(" / ")); };
        check(atLoad.contains(QLatin1String("frequencies")) && plain.isEmpty()
                  && hinted.startsWith(QLatin1String("Texture slider")) && !hinted.contains(QLatin1String("frequencies")),
              QStringLiteral("texture dalla Library -> solo il suo messaggio (load '%1', senza hint '%2', Mandelbrot '%3')")
                  .arg(flat(atLoad), flat(plain), flat(hinted)));
        if (m_mw->isAnythingMoving()) m_mw->performMasterStop();
    }

    // RAMO DI UN PERCORSO PER POSIZIONE: dopo il riordino della libreria un
    // record sta in records/Rotations/Parametric/Surfaces/..., e il Save
    // Record lo rifiutava ("must be saved exclusively in the 'Records'
    // folder") perche' cercava "/surfaces/" nel percorso.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Salvataggi: il ramo dalla posizione, non dal nome =="));
    {
        using LibraryFolders::Branch;
        const QString r = LibraryFolders::root();
        const struct { QString path; Branch want; } cases[] = {
            { r + QStringLiteral("/records/Rotations/Parametric/Surfaces/Multimesh/X.json"), Branch::Records },
            { r + QStringLiteral("/records/Textures/Sounds"), Branch::Records },
            { r + QStringLiteral("/surfaces/Parametric/Records/X.json"), Branch::Surfaces },
            { r + QStringLiteral("/textures/Procedurals"), Branch::Textures },
            { r + QStringLiteral("/sounds"), Branch::Sounds },
            { r + QStringLiteral("/recordsX/a.json"), Branch::None },
            { QDir::tempPath() + QStringLiteral("/surfaces/a.json"), Branch::None },
        };
        QStringList bad;
        for (const auto &c : cases)
            if (LibraryFolders::branchOf(c.path) != c.want) bad << QDir(r).relativeFilePath(c.path);
        check(bad.isEmpty(), QStringLiteral("branchOf sui percorsi della libreria riordinata%1")
                                 .arg(bad.isEmpty() ? QString() : QStringLiteral(": sbagliati ") + bad.join(QStringLiteral(", "))));

        // Save Record vero in una cartella che si chiama "Surfaces" fuori dalla
        // libreria: prima rifiutato per il nome, ora scritto.
        QTemporaryDir tmp;
        const QString recPath = tmp.path() + QStringLiteral("/records/Rotations/Parametric/Surfaces/Saved.json");
        QDir().mkpath(QFileInfo(recPath).absolutePath());
        const int popups = m_popupsClosed;
        m_acceptNextDialog = true;   // la domanda sui messaggi del record
        m_mw->m_presetSerializer->saveMotion(recPath);
        m_acceptNextDialog = false;
        check(QFileInfo::exists(recPath) && m_popupsClosed == popups,
              QStringLiteral("Save Record in .../records/.../Surfaces/ -> scritto, nessun rifiuto (file %1, popup %2)")
                  .arg(onOff(QFileInfo::exists(recPath))).arg(m_popupsClosed - popups));
    }

    runScriptDockScenarios();
    runTextureTargetScenarios();
    runTextureOwnerScenarios();
    runMeshImageScenarios();
    runMeshClockScenarios();
    runRecordTextureScenarios();
    runLibraryFolderScenarios();
    runLibraryPasteScenarios();
    runLibraryRenameScenarios();
    runLibraryNameClashScenarios();
    runResetSceneScenarios();
    runResetButtonScenarios();
    runBorderScenarios();
    runMeshCountScenarios();
    runStepsScenarios();
    runShapeBackgroundScenarios();
    runRollScenarios();
    runLightingScenarios();
    runPoleNormalScenario();
    runErgosphereInsideScenario();
    runPanoramaScenarios();
    runPathUpScenarios();
    runFlatPanScenarios();
    runDisabledLookScenarios();
    runVideoFrameScenarios();
    runImageCaptureScenarios();
    runAnimatedLoadScenarios();
    runLoadOrderScenarios();

    finish();
}

void ScenarioTest::runAnimatedLoadScenarios()
{
    Ui::MainWindow *ui = m_mw->ui;
    auto click = [this](QAbstractButton *b) { b->click(); wait(200); };
    auto stepsOn = [&] {
        return QStringLiteral("gate %1, Steps %2")
            .arg(onOff(m_mw->m_emptySceneGated), onOff(ui->stepSlider->isEnabled()));
    };

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Superficie animata da equazioni: comandi del dock RENDERER =="));
    m_discardOnPrompt = true;
    ui->tabModeSelector->setCurrentIndex(0);  wait(1200);

    // Per nome e non per percorso: la libreria si riordina.
    const QStringList rels = presetsWhere([](const LibraryItem &item, bool isRecord) {
        return !isRecord && item.name == QLatin1String("Warping Torus");
    });
    if (rels.isEmpty()) {
        check(false, QStringLiteral("superficie 'Warping Torus' non trovata nella libreria"));
    } else if (loadSurface(rels.first())) {
        if (!ui->radioSurface->isChecked()) click(ui->radioSurface);
        check(m_mw->isEquationModuleMoving() && !m_mw->m_emptySceneGated && ui->stepSlider->isEnabled(),
              QStringLiteral("Warping Torus caricata, in moto -> %1").arg(stepsOn()));
        checkSurfaceControls(QStringLiteral("Warping Torus caricata"));
    }

    // Stessa via dal NEW: scena vuota, poi equazioni con 't' e Run.
    pressNew();
    m_discardOnPrompt = true;
    check(m_mw->m_emptySceneGated, QStringLiteral("NEW -> gate della scena vuota acceso"));
    ui->lineX->setPlainText(QStringLiteral("(0.8 + 0.3*cos(v))*cos(u + t)"));
    ui->lineY->setPlainText(QStringLiteral("(0.8 + 0.3*cos(v))*sin(u + t)"));
    ui->lineZ->setPlainText(QStringLiteral("0.3*sin(v)"));
    wait(300);
    // Il NEW svuota anche il dominio, e il Run lo pretende.
    typeInField(ui->uMinEdit, QStringLiteral("0"));
    typeInField(ui->uMaxEdit, QStringLiteral("2*pi"));
    typeInField(ui->vMinEdit, QStringLiteral("0"));
    typeInField(ui->vMaxEdit, QStringLiteral("2*pi"));
    if (ui->btnRunParametric->isEnabled()) {
        click(ui->btnRunParametric);  wait(800);
        check(m_mw->isEquationModuleMoving() && !m_mw->m_emptySceneGated && ui->stepSlider->isEnabled(),
              QStringLiteral("NEW, equazioni con 't', Run -> %1").arg(stepsOn()));
        checkSurfaceControls(QStringLiteral("NEW, equazioni con 't', Run"));
    } else {
        check(false, QStringLiteral("NEW, equazioni scritte -> tasto Run spento"));
    }

    // SCRIPT METRICO dal NEW (runMetricScript): la mesh la costruisce il flusso
    // geodetico DOPO il suo primo riallineamento del master. Kerr, coi campi
    // del preset scritti a mano: mappa, condizioni iniziali, dominio, script.
    pressNew();
    m_discardOnPrompt = true;
    const QStringList kerr = presetsWhere([](const LibraryItem &item, bool isRecord) {
        return !isRecord && item.scriptCode.contains(QLatin1String("return mat3"))
            && QFileInfo(item.filePath).baseName() == QLatin1String("Kerr");
    });
    if (kerr.isEmpty()) {
        check(false, QStringLiteral("superficie metrica 'Kerr' non trovata nella libreria"));
    } else {
        LibraryManager lm;
        const LibraryItem k = lm.parseJson(m_root + QLatin1Char('/') + kerr.first(), LibraryType::Surface);
        ui->lineX->setPlainText(k.metricMapX);  ui->lineY->setPlainText(k.metricMapY);
        ui->lineZ->setPlainText(k.metricMapZ);  ui->lineP->setPlainText(k.metricMapP);
        ui->lnU->setPlainText(k.geoU0);  ui->lnV->setPlainText(k.geoV0);  ui->lnW->setPlainText(k.geoW0);
        ui->lndU->setPlainText(k.geoDU); ui->lndV->setPlainText(k.geoDV); ui->lndW->setPlainText(k.geoDW);
        ui->lineConform->setPlainText(k.geoConform);
        typeInField(ui->uMinEdit, QString::number(k.uMin));
        typeInField(ui->uMaxEdit, QString::number(k.uMax));
        typeInField(ui->vMinEdit, QString::number(k.vMin));
        typeInField(ui->vMaxEdit, QString::number(k.vMax));
        setScriptMode(MainWindow::ScriptModeSurface);
        ui->txtScriptEditor->setPlainText(k.scriptCode);
        wait(300);
        click(ui->btnRunCurrentScript);  wait(1200);
        check(!m_mw->isSceneEmpty() && !m_mw->m_emptySceneGated && ui->stepSlider->isEnabled(),
              QStringLiteral("NEW, script metrico Kerr, Run -> scena %1, %2")
                  .arg(m_mw->isSceneEmpty() ? QStringLiteral("vuota") : QStringLiteral("piena"), stepsOn()));
        checkSurfaceControls(QStringLiteral("NEW, script metrico Kerr, Run"));
    }
    m_discardOnPrompt = false;
}

void ScenarioTest::runLoadOrderScenarios()
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    SurfaceEngine *eng = gl->getEngine();

    // Un rappresentante per tipo di scena. nullptr = tasto NEW.
    struct Kind { const char *name; const char *rel; };
    const Kind all[] = {
        { "NEW",                       nullptr },
        { "equazioni",                 "surfaces/Parametric/Surfaces/Equations/R3/Torus.json" },
        // Vincolo esplicito (explicitU): dopo di lui gli script restavano in
        // ConstraintU, con u = 0, e il Calabi-Yau usciva vuoto (10-17). Con
        // gli altri due vincoli e la composizione (defU/V/W): lo stato di
        // giugno (Hopf, vincolo in V, poi una composizione: limiti V svuotati).
        { "vincolo in U",              "surfaces/Parametric/Surfaces/Equations/R3/Oloid.json" },
        { "vincolo in V",              "records/Animations/Parametric/Surfaces/Equations/S3/Hopf.json" },
        { "vincolo in W",              "surfaces/Parametric/Surfaces/Equations/S3/Wound Sphere.json" },
        { "composizione",              "surfaces/Parametric/Surfaces/Equations/H2xR/Hyperbolic Saddle.json" },
        { "script parametrico",        "records/Static/Symmetrized Double Enneper.json" },
        { "tubo 4D",                   "records/Rotations/Parametric/Solid Curves/Single Curves/Clifford Knot Rotating.json" },
        { "tubi da script",            "records/Rotations/Parametric/Solid Curves/Multi Curves/Borromean Rings Spinning.json" },
        { "multi-tubo",                "records/Rotations/Parametric/Solid Curves/Multi Curves/Hopf Fibers Ring Rotating.json" },
        { "flusso geodetico",          "records/Animations/Parametric/Surfaces/Geodesic Flows/Breathing Hyperboloid.json" },
        { "script metrico",            "records/Rotations/Parametric/Surfaces/Geodesic Flows/Black Holes/Kerr.json" },
        { "Ray Marching",              "records/Rotations/Implicit/3D/Blobs.json" },
        { "Ray Marching script",       "records/Rotations/Implicit/3D/Ergosphere.json" },
        { "Cross Section",             "records/Animations/Implicit/Cross Sections/Duocylinder.json" },
        { "multi-mesh a sezioni",      "surfaces/Parametric/Surfaces/Multi Meshes/S3/Hopf Tori Mesh Colors.json" },
        { "bordo",                     "surfaces/Parametric/Solid Curves/Borders/Mobius.json" },
    };

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Ordine dei caricamenti: ogni tipo di scena dopo ogni altro =="));

    // Solo i tipi il cui file c'e': un load fallito lascerebbe a schermo il
    // predecessore e falserebbe la coppia successiva.
    std::vector<Kind> kinds;
    for (const Kind &k : all) {
        if (k.rel && !QFileInfo::exists(m_root + QLatin1Char('/') + QString::fromLatin1(k.rel))) {
            check(false, QStringLiteral("ordine dei load: manca il rappresentante di '%1' (%2)")
                             .arg(QString::fromLatin1(k.name), QString::fromLatin1(k.rel)));
            continue;
        }
        kinds.push_back(k);
    }
    const int n = (int)kinds.size();
    if (n < 2) return;

    // GIRO EULERIANO del grafo completo orientato (Hierholzer): ogni coppia
    // ordinata (prima, dopo) compare una volta sola, n(n-1) load in tutto
    // invece del doppio che costerebbe ricaricare il predecessore ogni volta.
    std::vector<std::vector<int>> out(n);
    for (int i = 0; i < n; ++i)
        for (int j = n - 1; j >= 0; --j)
            if (i != j) out[i].push_back(j);
    std::vector<int> stack{ 0 }, tour;
    while (!stack.empty()) {
        const int v = stack.back();
        if (!out[v].empty()) {
            stack.push_back(out[v].back());
            out[v].pop_back();
        } else {
            tour.push_back(v);
            stack.pop_back();
        }
    }
    std::reverse(tour.begin(), tour.end());

    // L'IMPRONTA: cio' che dipende solo dal preset caricato, non dal tempo.
    auto shaderHash = [](const QString &src) {
        return QString::fromLatin1(QCryptographicHash::hash(src.toUtf8(), QCryptographicHash::Md5).toHex().left(10));
    };
    auto vertexSource = [&]() {
        QString vs = gl->createVertexShaderSource(gl->m_eqX, gl->m_eqY, gl->m_eqZ, gl->m_eqW);
        if (gl->isCustomMesh()) {
            // Sulla mesh custom il ramo #else di getRawPosition non si compila:
            // ci restano le equazioni della superficie di prima, innocue.
            const int i = vs.indexOf(QLatin1String("#ifdef CUSTOM_MESH"));
            const int e = (i < 0) ? -1 : vs.indexOf(QLatin1String("#else"), i);
            const int f = (e < 0) ? -1 : vs.indexOf(QLatin1String("#endif"), e);
            if (e >= 0 && f > e) vs.remove(e, f - e);
        }
        return vs;
    };
    struct Snapshot { QMap<QString, QString> items; QString vs, fs; };
    auto snapshot = [&](bool isNew) {
        Snapshot s;
        const bool rm = m_mw->implicitMode();
        // NEW non cambia linguetta (scena vuota nella modalita' in cui si e',
        // decisione dell'utente): per lui modalita' e linguetta seguono per
        // scelta la scena precedente e non entrano nell'impronta.
        if (!isNew) {
            s.items[QStringLiteral("modalita'")] = rm ? (m_mw->m_scene.crossSectionTab ? QStringLiteral("Cross Section")
                                                                                         : QStringLiteral("Ray Marching"))
                                                      : QStringLiteral("parametrico");
            s.items[QStringLiteral("linguetta Solid Curve")] = onOff(m_mw->tubesShown());
        }
        s.items[QStringLiteral("tubo nel motore")] = onOff(eng->isTubeModeActive());
        s.items[QStringLiteral("tubo da script")] = onOff(eng->isTubeModeActive() && eng->isTubeFromScript());
        s.items[QStringLiteral("script nel motore")] = onOff(eng->isScriptModeActive());
        s.items[QStringLiteral("mesh custom")] = onOff(gl->isCustomMesh());
        // Il flusso geodetico: la mesh la calcola un calcolatore a parte, da
        // ingressi passati per esteso (mappa, i 7 campi del flusso, metrica,
        // limiti, passi, costanti). Senza la loro chiave un ingresso rimasto
        // dal preset di prima darebbe una mesh sbagliata ma non vuota, e
        // nessun'altra voce dell'impronta se ne accorgerebbe.
        s.items[QStringLiteral("flusso geodetico")] = gl->isCustomMesh()
            ? QString::fromLatin1(eng->geodesicFlowKey().toHex().left(10)) : QStringLiteral("-");
        s.items[QStringLiteral("cutout")] = onOff(!eng->getCutoutCodeGLSL().trimmed().isEmpty());
        s.items[QStringLiteral("bordo")] = onOff(gl->m_borderRadius > 0.0f);
        s.items[QStringLiteral("campo Meshes")] = ui->lineMeshCount->text()
            + (ui->lineMeshCount->isEnabled() ? QStringLiteral(" acceso") : QStringLiteral(" spento"));
        s.items[QStringLiteral("ambito")] = m_mw->meshScopeAll() ? QStringLiteral("All") : QStringLiteral("Mesh");
        QString used;
        const QList<QPair<QChar, QSlider *>> sliders = {
            { QLatin1Char('A'), ui->aSlider }, { QLatin1Char('B'), ui->bSlider }, { QLatin1Char('C'), ui->cSlider },
            { QLatin1Char('D'), ui->dSlider }, { QLatin1Char('E'), ui->eSlider }, { QLatin1Char('F'), ui->fSlider } };
        for (const auto &ls : sliders)
            if (ls.second->isEnabled()) used += ls.first;
        s.items[QStringLiteral("costanti accese")] = used.isEmpty() ? QStringLiteral("-") : used;
        // Parti, vincolo e vertex shader esistono solo nel parametrico: per NEW,
        // la cui modalita' segue la scena di prima, dipenderebbero da lei.
        if (!rm && !isNew) {
            s.items[QStringLiteral("parti")] = QString::number(eng->getMeshParts().size());
            s.items[QStringLiteral("vincolo")] = QString::number(int(eng->getConstraintMode()));
            s.vs = vertexSource();
            s.items[QStringLiteral("vertex shader")] = shaderHash(s.vs);
        }
        s.fs = gl->createFragmentShaderSource(gl->m_customFragmentCode);
        s.items[QStringLiteral("fragment shader")] = shaderHash(s.fs);
        return s;
    };

    // LA SCENA SI DISEGNA: dopo ogni load (non NEW) una parte apprezzabile
    // dell'immagine non e' lo sfondo. L'impronta confronta lo stato, non i
    // pixel: uno schermo vuoto per una causa che non vi entra passerebbe.
    // Pixel uguali a quello nell'angolo = sfondo (con un'immagine di sfondo
    // il controllo non distingue nulla, e passa).
    auto drawnFraction = [&]() {
        const QImage im = gl->grabFramebuffer().convertToFormat(QImage::Format_RGB32);
        if (im.isNull() || im.width() < 4 || im.height() < 4) return 0.0;
        const QRgb bg = im.pixel(2, 2);
        qint64 seen = 0, total = 0;
        for (int y = 0; y < im.height(); y += 2) {
            const QRgb *row = reinterpret_cast<const QRgb *>(im.constScanLine(y));
            for (int x = 0; x < im.width(); x += 2, ++total)
                if (row[x] != bg) ++seen;
        }
        return double(seen) / double(std::max<qint64>(1, total));
    };
    QStringList empty;

    // results[dopo][prima]
    std::vector<QMap<int, Snapshot>> results(n);
    m_discardOnPrompt = true;
    for (size_t step = 0; step < tour.size(); ++step) {
        const Kind &k = kinds[tour[step]];
        if (!k.rel) {
            pressNew();
            m_discardOnPrompt = true;
        } else {
            const QString rel = QString::fromLatin1(k.rel);
            if (!(rel.startsWith(QLatin1String("records/")) ? loadRecord(rel) : loadSurface(rel))) continue;
            const double drawn = drawnFraction();
            if (drawn < 0.002)
                empty << QStringLiteral("%1 dopo %2 (%3% dei pixel)")
                             .arg(QString::fromLatin1(k.name),
                                  step > 0 ? QString::fromLatin1(kinds[tour[step - 1]].name) : QStringLiteral("l'avvio"))
                             .arg(drawn * 100.0, 0, 'f', 3);
        }
        if (step > 0) results[tour[step]][tour[step - 1]] = snapshot(!k.rel);
    }
    check(empty.isEmpty(), QStringLiteral("ogni tipo di scena si disegna dopo ogni altro%1")
                               .arg(empty.isEmpty() ? QString() : QStringLiteral(": scena vuota per ") + empty.join(QStringLiteral("; "))));

    // CONFRONTO: per ogni tipo, l'impronta piu' frequente e' quella giusta.
    QDir().mkpath(m_outDir + QStringLiteral("/load-order"));
    auto fileTag = [](const char *name) {
        return QString::fromLatin1(name).replace(QLatin1Char(' '), QLatin1Char('-')).replace(QLatin1Char('\''), QString());
    };
    for (int target = 0; target < n; ++target) {
        const QMap<int, Snapshot> &byPred = results[target];
        if (byPred.isEmpty()) continue;
        QMap<QString, int> votes;
        auto key = [](const Snapshot &s) {
            QStringList parts;
            for (auto it = s.items.cbegin(); it != s.items.cend(); ++it) parts << it.key() + QLatin1Char('=') + it.value();
            return parts.join(QLatin1Char(';'));
        };
        for (const Snapshot &s : byPred) ++votes[key(s)];
        QString majority;
        for (auto it = votes.cbegin(); it != votes.cend(); ++it)
            if (majority.isEmpty() || it.value() > votes.value(majority)) majority = it.key();
        const Snapshot *ref = nullptr;
        for (const Snapshot &s : byPred)
            if (key(s) == majority) { ref = &s; break; }

        QStringList bad;
        for (auto it = byPred.cbegin(); it != byPred.cend(); ++it) {
            const Snapshot &s = it.value();
            if (key(s) == majority) continue;
            QStringList diff;
            for (auto d = s.items.cbegin(); d != s.items.cend(); ++d)
                if (ref->items.value(d.key()) != d.value())
                    diff << QStringLiteral("%1 %2 (di solito %3)").arg(d.key(), d.value(),
                                                                     ref->items.value(d.key(), QStringLiteral("assente")));
            for (auto d = ref->items.cbegin(); d != ref->items.cend(); ++d)
                if (!s.items.contains(d.key()))
                    diff << QStringLiteral("%1 assente (di solito %2)").arg(d.key(), d.value());
            bad << QStringLiteral("dopo %1: %2").arg(QString::fromLatin1(kinds[it.key()].name), diff.join(QStringLiteral(", ")));
            // I sorgenti, per il diff a mano.
            const QString base = m_outDir + QStringLiteral("/load-order/") + fileTag(kinds[target].name)
                                 + QStringLiteral("_dopo_") + fileTag(kinds[it.key()].name);
            for (const auto &[ext, mine, theirs] : { std::tuple<const char *, QString, QString>{ "vert", s.vs, ref->vs },
                                                     std::tuple<const char *, QString, QString>{ "frag", s.fs, ref->fs } }) {
                if (mine == theirs) continue;
                QFile a(base + QLatin1Char('.') + QString::fromLatin1(ext));
                if (a.open(QIODevice::WriteOnly)) a.write(mine.toUtf8());
                QFile b(base + QStringLiteral(".di-solito.") + QString::fromLatin1(ext));
                if (b.open(QIODevice::WriteOnly)) b.write(theirs.toUtf8());
            }
        }
        check(bad.isEmpty(),
              QStringLiteral("%1 -> stessa scena dopo %2 predecessori%3")
                  .arg(QString::fromLatin1(kinds[target].name)).arg(byPred.size())
                  .arg(bad.isEmpty() ? QString() : QStringLiteral(": ") + bad.join(QStringLiteral("; "))));
    }
    if (m_mw->isAnythingMoving()) m_mw->performMasterStop();

    // ROTAZIONE COL MOUSE DOPO IL LOAD. Il Twisted Fiber Tube aveva nel
    // camera3D un quaternione nullo (rot_w = rot_x = rot_y = rot_z = 0): ogni
    // trascinamento lo moltiplicava e restava nullo, l'oggetto si zoomava ma
    // non ruotava. Ora setRotationQuat lo prende per l'identita' (e il preset
    // ha rot_w = 1); qui anche un quaternione nullo forzato.
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/SL(2,R)/Twisted Fiber Tube.json"))) {
        auto drag = [&]() {
            const QPointF a(gl->width() / 2.0, gl->height() / 2.0), b = a + QPointF(60.0, 25.0);
            QMouseEvent press(QEvent::MouseButtonPress, a, gl->mapToGlobal(a), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(gl, &press);
            for (int i = 1; i <= 6; ++i) {
                const QPointF p = a + (b - a) * (i / 6.0);
                QMouseEvent move(QEvent::MouseMove, p, gl->mapToGlobal(p), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
                QCoreApplication::sendEvent(gl, &move);
                wait(20);
            }
            QMouseEvent release(QEvent::MouseButtonRelease, b, gl->mapToGlobal(b), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(gl, &release);
            wait(200);
        };
        for (int forced = 0; forced < 2; ++forced) {
            if (forced) gl->setRotationQuat(QQuaternion(0.0f, 0.0f, 0.0f, 0.0f));
            const QQuaternion before = gl->getRotationQuat();
            drag();
            const QQuaternion after = gl->getRotationQuat();
            const float moved = (after - before).length();
            check(after.lengthSquared() > 0.5f && moved > 1e-3f,
                  QStringLiteral("Twisted Fiber Tube%1 -> il trascinamento col mouse ruota l'oggetto "
                                 "(quaternione |%2|, spostato di %3)")
                      .arg(forced ? QStringLiteral(" con quaternione nullo forzato") : QString())
                      .arg(after.length(), 0, 'f', 3).arg(moved, 0, 'f', 3));
        }
    }
    m_discardOnPrompt = false;
}

void ScenarioTest::runBorderScenarios()
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    auto click = [this](QAbstractButton *b) { b->click(); wait(200); };
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Bordo della superficie =="));
    const QString kTorus   = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json");
    const QString kSphere  = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Sphere.json");
    const QString kEnneper = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Symmetrized Double Enneper.json");
    const QString kMobius  = QStringLiteral("surfaces/Parametric/Surfaces/Equations/Non-orientables/Mobius Strip.json");

    // Frazione di pixel che cambiano fra due fotogrammi (soglia per canale 8).
    auto changed = [](const QImage &a0, const QImage &b0) -> double {
        const QImage a = a0.convertToFormat(QImage::Format_RGB32);
        const QImage b = b0.convertToFormat(QImage::Format_RGB32);
        if (a.size() != b.size() || a.isNull()) return 1.0;
        qint64 n = 0;
        for (int y = 0; y < a.height(); ++y) {
            const QRgb *pa = reinterpret_cast<const QRgb*>(a.constScanLine(y));
            const QRgb *pb = reinterpret_cast<const QRgb*>(b.constScanLine(y));
            for (int x = 0; x < a.width(); ++x)
                if (qAbs(qRed(pa[x]) - qRed(pb[x])) > 8 || qAbs(qGreen(pa[x]) - qGreen(pb[x])) > 8
                    || qAbs(qBlue(pa[x]) - qBlue(pb[x])) > 8) ++n;
        }
        return double(n) / (double(a.width()) * a.height());
    };
    // Bordo acceso dallo slider, come l'utente: fotogramma prima e dopo. Il
    // fotogramma col bordo resta nel report (border-<nome>.png), da guardare.
    auto borderEffect = [&](int sliderValue, const QString &name) -> double {
        const QImage before = gl->grabFramebuffer();
        ui->borderThicknessSlider->setValue(sliderValue);  wait(600);
        const QImage after = gl->grabFramebuffer();
        after.save(m_outDir + QStringLiteral("/border-") + name + QStringLiteral(".png"));
        return changed(before, after);
    };
    auto pct = [](double f) { return QString::number(f * 100.0, 'f', 3) + QLatin1Char('%'); };

    // Bersaglio Border: i suoi controlli, su una superficie aperta e senza
    // bordo nel preset (sulle chiuse il radio e' spento, vedi sotto).
    if (loadSurface(kEnneper)) {
        waitBorderProbe();
        check(gl->borderRadius() == 0.0f && ui->radioBorder->isEnabled(),
              QStringLiteral("superficie caricata -> nessun bordo, radio Border acceso"));
        click(ui->radioBorder);
        // Border col bordo spento lo accende al default 0.50 (raggio 0.01); il
        // minimo dello slider (primo scatto) e' 0.25.
        check(qAbs(gl->borderRadius() - 0.01f) < 1e-5f && ui->borderThicknessSlider->value() == 17
                  && ui->lblValBorderThickness->text() == QLatin1String("0.50"),
              QStringLiteral("Border col bordo spento -> bordo al default 0.50 (motore %1, slider %2, '%3')")
                  .arg(gl->borderRadius()).arg(ui->borderThicknessSlider->value())
                  .arg(ui->lblValBorderThickness->text()));
        check(m_mw->editingBorder() && ui->borderThicknessSlider->isEnabled()
                  && ui->chkBoxTexture->isEnabled() && !ui->chkBoxTexture->isChecked()
                  && ui->sliderR->value() == 255
                  && ui->sliderG->value() == 255 && ui->sliderB->value() == 255,
              QStringLiteral("Border -> spessore regolabile, texture del bordo spenta, RGB sul bianco del bordo (%1 %2 %3)")
                  .arg(ui->sliderR->value()).arg(ui->sliderG->value()).arg(ui->sliderB->value()));
        const QString target = editTargetProblem();
        check(target.isEmpty(), QStringLiteral("Border -> bersaglio coerente%1")
                                    .arg(target.isEmpty() ? QString() : QStringLiteral(": ") + target));

        ui->borderThicknessSlider->setValue(50);  wait(300);
        // Scala mostrata 0.25..10, raggio = valore * 0.02: 50 -> 2.64.
        check(qAbs(gl->borderRadius() - 2.6385f * 0.02f) < 1e-4f
                  && ui->lblValBorderThickness->text() == QLatin1String("2.64"),
              QStringLiteral("slider a 50 -> spessore 2.64 nell'etichetta, raggio 0.0528 nel motore (%1, '%2')")
                  .arg(gl->borderRadius()).arg(ui->lblValBorderThickness->text()));
        ui->borderThicknessSlider->setValue(1);  wait(200);
        check(ui->lblValBorderThickness->text() == QLatin1String("0.25"),
              QStringLiteral("slider a 1 -> minimo 0.25 ('%1')").arg(ui->lblValBorderThickness->text()));
        ui->borderThicknessSlider->setValue(100);  wait(200);
        check(qAbs(gl->borderRadius() - 0.2f) < 1e-5f && ui->lblValBorderThickness->text() == QLatin1String("10.00"),
              QStringLiteral("slider a 100 -> 10.00, raggio 0.2 (%1)").arg(gl->borderRadius()));
        ui->borderThicknessSlider->setValue(0);  wait(300);
        check(gl->borderRadius() == 0.0f && ui->lblValBorderThickness->text() == QLatin1String("0.00"),
              QStringLiteral("slider a 0 -> nessun bordo"));
        // Clic sulla corsa e frecce: passi fissi sul valore mostrato, come le
        // costanti (sulla curva il passo di Qt in fondo valeva quasi 2).
        auto stepTo = [&](QAbstractSlider::SliderAction a, const char *want, const QString &what) {
            ui->borderThicknessSlider->triggerAction(a);  wait(150);
            const QString got = ui->lblValBorderThickness->text();
            check(got == QLatin1String(want) && qAbs(gl->borderRadius() - got.toFloat() * 0.02f) < 1e-5f,
                  QStringLiteral("%1 -> %2 ('%3', raggio %4)").arg(what, QLatin1String(want), got).arg(gl->borderRadius()));
        };
        stepTo(QAbstractSlider::SliderPageStepAdd,   "0.25", QStringLiteral("bordo spento, clic sulla corsa"));
        stepTo(QAbstractSlider::SliderPageStepAdd,   "0.35", QStringLiteral("clic sulla corsa"));
        stepTo(QAbstractSlider::SliderSingleStepAdd, "0.36", QStringLiteral("freccia"));
        stepTo(QAbstractSlider::SliderPageStepSub,   "0.26", QStringLiteral("clic indietro"));
        stepTo(QAbstractSlider::SliderPageStepSub,   "0.25", QStringLiteral("clic indietro sotto il minimo"));
        stepTo(QAbstractSlider::SliderPageStepSub,   "0.00", QStringLiteral("clic indietro dal minimo"));
        ui->borderThicknessSlider->setValue(91);  wait(200);
        const float before = gl->borderRadius() / 0.02f;
        ui->borderThicknessSlider->triggerAction(QAbstractSlider::SliderPageStepAdd);  wait(150);
        check(qAbs(gl->borderRadius() / 0.02f - before - 0.1f) < 0.006f,
              QStringLiteral("in fondo alla corsa, clic -> +0.1 (%1 -> %2)")
                  .arg(before, 0, 'f', 2).arg(gl->borderRadius() / 0.02f, 0, 'f', 2));
        stepTo(QAbstractSlider::SliderToMaximum,     "10.00", QStringLiteral("fondo corsa"));
        stepTo(QAbstractSlider::SliderPageStepAdd,   "10.00", QStringLiteral("clic oltre il massimo"));
        // Wireframe col bersaglio Border: gli slider restano sul bordo.
        click(ui->radioWF);
        check(m_mw->editingBorder(), QStringLiteral("Wireframe col bersaglio Border -> il bersaglio resta Border"));
        click(ui->radioBasic);
        // Trasparenza: col Border agiva sulla superficie (il bordo e' sempre
        // opaco); spenta col perche', la luce resta. Su Shape torna.
        const float alpha0 = gl->globalAlpha();
        check(!ui->alphaSlider->isEnabled() && ui->panelSliderTrans->toolTip().contains(QLatin1String("opaque"))
                  && ui->lightSlider->isEnabled(),
              QStringLiteral("Border -> Transparency spenta col perche' nel tooltip, Light accesa"));
        ui->borderThicknessSlider->setValue(0);  wait(300);
        click(ui->radioSurface);
        check(ui->alphaSlider->isEnabled() && ui->panelSliderTrans->toolTip().isEmpty() && gl->globalAlpha() == alpha0,
              QStringLiteral("di nuovo Shape -> Transparency accesa, trasparenza della superficie intatta"));
    }

    // SUPERFICI CHIUSE (chiesto dall'utente il 10-17): ogni lato e' una
    // cucitura, un polo o giace su un'altra parte, il bordo non comparirebbe, e
    // radio e spessore accesi sporcavano la scena senza effetto a schermo
    // (avviso di salvataggio al cambio di record). La sonda dei lati coperti,
    // a bordo spento, spegne il radio Border col perche' nel tooltip; sulle
    // aperte resta acceso. Alternate, perche' fino alla sonda il radio resta
    // com'era per la superficie di prima. Anche flussi geodetici (test sulla
    // CPU) e multi-mesh.
    // Superfici aperte SENZA bordo nel preset (col bordo salvato il radio resta
    // acceso comunque, per spegnerlo).
    // Forellini ai poli (10-17): Heisenberg e Berestovskii Sphere hanno il
    // dominio che si ferma appena prima del polo (anello allo 0.2-0.3% del
    // piu' grande): chiuse. Ai due lati della soglia dell'1%: le punte ad ago
    // della Pseudosphere (3.7%) e la punta della Kuen restano orli.
    for (const auto &c : { std::pair<const char *, bool>{ "Equations/R3/Torus", false },
                           { "Equations/H3/Mobius Band", true },
                           { "Equations/R3/Sphere", false },
                           { "Geodesic Flows/R3/Twisted Torus Ribbon", true },
                           { "Multi Meshes/S3/Hopf Tori", false },
                           { "Multi Meshes/R4/Calabi-Yau", true },
                           { "Equations/S3/Non-orientables/Klein Bottle 2", false },
                           { "Equations/H2xR/Hyperbolic Saddle", true },
                           { "Equations/S3/Wound Sphere", false },
                           { "Equations/R3/Symmetrized Double Enneper", true },
                           { "Multi Meshes/Torus Necklace", false },
                           { "Equations/R3/Pseudosphere", true },
                           { "Equations/NIL/Heisenberg Sphere", false },
                           { "Equations/R3/Kuen", true },
                           { "Equations/NIL/Berestovskii Sphere", false },
                           { "Equations/R3/Dini's Surface", true },
                           { "Equations/R3/Oloid", false } }) {
        const QString path = QStringLiteral("surfaces/Parametric/Surfaces/%1.json").arg(QString::fromUtf8(c.first));
        if (!loadSurface(path)) continue;
        waitBorderProbe();
        const bool on = ui->radioBorder->isEnabled();
        const bool saysClosed = ui->radioBorder->toolTip().contains(QLatin1String("closed"));
        check(on == c.second && saysClosed == !c.second,
              QStringLiteral("%1 -> radio Border %2 (%3, tooltip %4)")
                  .arg(path, c.second ? QStringLiteral("acceso, la superficie ha un bordo")
                                      : QStringLiteral("spento, superficie chiusa"),
                       on ? QStringLiteral("acceso") : QStringLiteral("spento"),
                       saysClosed ? QStringLiteral("\"closed\"") : QStringLiteral("senza \"closed\"")));
        if (!c.second) {
            click(ui->radioBorder);
            check(gl->borderRadius() == 0.0f && !m_mw->editingBorder(),
                  QStringLiteral("%1, clic su Border spento -> nessun bordo, bersaglio Surface").arg(path));
            checkDirty(QStringLiteral("%1, clic su Border spento").arg(path), false, false, false);
        }
    }

    // Col bordo ACCESO su una superficie chiusa (un preset salvato cosi': il
    // Warping Torus della libreria lo era, ripulito il 10-17) il radio resta
    // spento: il bordo non si vede. Sul toro solo cuciture, anche in wireframe
    // (prima le linee collassavano sulla cucitura: un tratteggio); sulla sfera
    // cucitura e due poli.
    if (loadSurface(kTorus)) {
        waitBorderProbe();
        const double torus = borderEffect(50, QStringLiteral("torus"));
        check(!ui->radioBorder->isEnabled(),
              QStringLiteral("toro col bordo acceso dallo spessore -> radio Border spento, il bordo non si vede"));
        check(torus < 0.002, QStringLiteral("toro (solo cuciture) -> bordo invisibile (pixel cambiati %1)").arg(pct(torus)));
        ui->borderThicknessSlider->setValue(0);  wait(400);
        const QImage noBorder = gl->grabFramebuffer();
        gl->setBorderRenderMode(2);
        ui->borderThicknessSlider->setValue(50);  wait(500);
        const QImage wireBorder = gl->grabFramebuffer();
        wireBorder.save(m_outDir + QStringLiteral("/border-torus-wire.png"));
        const double torusWire = changed(noBorder, wireBorder);
        check(torusWire < 0.002, QStringLiteral("toro, bordo in wireframe -> nessuna linea sulle cuciture (pixel cambiati %1)")
                                     .arg(pct(torusWire)));
        gl->setBorderRenderMode(0);
        ui->borderThicknessSlider->setValue(0);  wait(500);
        check(!ui->radioBorder->isEnabled(), QStringLiteral("toro, bordo rispento -> radio Border ancora spento"));
    }

    // IL PERCORSO DELL'UTENTE (10-17): toro chiuso; un intervallo ridotto (u
    // max, Invio e Run) lo apre e Border si accende; acceso il bordo e richiuso il toro, il bordo
    // sparisce e con lui il radio: bersaglio di nuovo Shape, spessore fermo al
    // suo valore. Riaprendo il toro il bordo ricompare uguale.
    if (loadSurface(kTorus)) {
        waitBorderProbe();
        check(!ui->radioBorder->isEnabled(), QStringLiteral("toro chiuso -> radio Border spento"));
        const QString uMax0 = ui->uMaxEdit->text();
        typeInField(ui->uMaxEdit, QStringLiteral("3.14"));
        pressEnter(ui->uMaxEdit);
        ui->btnRunParametric->click();  wait(800);   // a superficie ferma il limite entra col Run
        waitBorderProbe();
        check(ui->radioBorder->isEnabled(), QStringLiteral("toro aperto (u fino a 3.14) -> radio Border acceso"));
        const QImage open0 = gl->grabFramebuffer();
        click(ui->radioBorder);  wait(600);
        const float radius = gl->borderRadius();
        const int slider = ui->borderThicknessSlider->value();
        const double shown = changed(open0, gl->grabFramebuffer());
        check(m_mw->editingBorder() && radius > 0.0f && shown > 0.001,
              QStringLiteral("toro aperto, Border -> bordo visibile (%1 dei pixel)").arg(pct(shown)));
        typeInField(ui->uMaxEdit, uMax0);
        pressEnter(ui->uMaxEdit);
        ui->btnRunParametric->click();  wait(800);   // a superficie ferma il limite entra col Run
        waitBorderProbe();
        wait(200);   // il gate rifa' i comandi di resa in coda
        check(!ui->radioBorder->isEnabled() && !m_mw->editingBorder() && !ui->borderThicknessSlider->isEnabled()
                  && ui->borderThicknessSlider->value() == slider && gl->borderRadius() == radius,
              QStringLiteral("toro richiuso col bordo acceso -> radio Border spento, bersaglio Shape, spessore "
                             "fermo al suo valore (radio %1, bersaglio %2, slider %3 %4, raggio %5)")
                  .arg(onOff(ui->radioBorder->isEnabled()),
                       m_mw->editingBorder() ? QStringLiteral("Border") : QStringLiteral("Shape"),
                       onOff(ui->borderThicknessSlider->isEnabled()))
                  .arg(ui->borderThicknessSlider->value()).arg(gl->borderRadius()));
        typeInField(ui->uMaxEdit, QStringLiteral("3.14"));
        pressEnter(ui->uMaxEdit);
        ui->btnRunParametric->click();  wait(800);   // a superficie ferma il limite entra col Run
        waitBorderProbe();
        const double again = changed(open0, gl->grabFramebuffer());
        check(ui->radioBorder->isEnabled() && gl->borderRadius() == radius && again > 0.001,
              QStringLiteral("toro riaperto -> radio Border acceso, bordo di nuovo visibile, stesso spessore (%1 dei pixel)")
                  .arg(pct(again)));
        ui->borderThicknessSlider->setValue(0);  wait(300);
    }

    // SUPERFICI ANIMATE (scelta dell'utente, 10-17): sempre chiusa -> Border
    // spento per tutta l'animazione; si apre in qualche istante -> spento
    // finche' e' chiusa, poi dalla prima apertura sempre acceso, senza lampeggi.
    // Un toro animato e la S3 Moving Plane restano chiusi: i due orli di
    // quest'ultima corrono uno sull'altro, incollati con uno scorrimento che
    // cambia nel tempo (prima della regola dell'incollatura ne usciva un bordo
    // a frammenti, lampeggiante). Il radio si guarda per una decina di
    // secondi: la sequenza deve essere tutta 0, o "0...01...1".
    const auto watchRadio = [&](const QString &what, bool opens) {
        waitBorderProbe();
        QString seen;
        for (int k = 0; k < 14; ++k) {
            seen += ui->radioBorder->isEnabled() ? QLatin1Char('1') : QLatin1Char('0');
            wait(700);
        }
        static const QRegularExpression opensOnce(QStringLiteral("^0+1+$"));
        const bool ok = opens ? opensOnce.match(seen).hasMatch() : !seen.contains(QLatin1Char('1'));
        check(gl->m_surfaceAnimating && ok,
              QStringLiteral("%1, animata -> radio Border %2 (radio nel tempo %3, animata %4)")
                  .arg(what, opens ? QStringLiteral("spento finche' e' chiusa, poi sempre acceso")
                                   : QStringLiteral("sempre spento"),
                       seen, onOff(gl->m_surfaceAnimating)));
    };
    for (const char *c : { "records/Animations/Parametric/Surfaces/Equations/S3/S3 Moving Plane.json",
                           "records/Animations/Parametric/Surfaces/Equations/H3/Torus.json" }) {
        const QString rel = QString::fromLatin1(c);
        if (loadRecord(rel)) watchRadio(rel, false);
    }
    // Una che si apre davvero, scritta qui: un toro chiuso finche' t < 3, poi
    // l'angolo u si accorcia fino al 70% (si apre una fessura), poi torna
    // chiuso e cosi' via. Accorciarlo e non allungarlo: un giro in piu' si
    // sovrappone al primo e gli orli restano dentro la superficie.
    pressNew();
    m_discardOnPrompt = true;
    ui->lineX->setPlainText(QStringLiteral("(0.8 + 0.3*cos(v))*cos(u*(1.0 - 0.3*max(sin(t - 3.0), 0.0)))"));
    ui->lineY->setPlainText(QStringLiteral("(0.8 + 0.3*cos(v))*sin(u*(1.0 - 0.3*max(sin(t - 3.0), 0.0)))"));
    ui->lineZ->setPlainText(QStringLiteral("0.3*sin(v)"));
    wait(300);
    typeInField(ui->uMinEdit, QStringLiteral("0"));
    typeInField(ui->uMaxEdit, QStringLiteral("2*pi"));
    typeInField(ui->vMinEdit, QStringLiteral("0"));
    typeInField(ui->vMaxEdit, QStringLiteral("2*pi"));
    if (ui->btnRunParametric->isEnabled()) {
        click(ui->btnRunParametric);
        watchRadio(QStringLiteral("NEW, toro che si apre per t > 3"), true);
    } else {
        check(false, QStringLiteral("NEW, toro che si apre scritto -> tasto Run spento"));
    }

    // Lo screenshot dell'utente (10-17): sulla S3 Moving Plane, mentre il bordo
    // compare e scompare, il tubo usciva ad anelli (campioni coperti uno ogni
    // quattro, sui nodi della griglia) e a pezzi (lato nascosto intero da tre
    // campioni fissi anche se scoperto per il 15%). Ora gli orli sono
    // un'incollatura e restano nascosti per intero; col bordo acceso, in
    // quattro istanti: niente tratteggi, tacche o lati persi.
    if (loadRecord(QStringLiteral("records/Animations/Parametric/Surfaces/Equations/S3/S3 Moving Plane.json"))) {
        QStringList all;
        for (int k = 0; k < 4; ++k) {
            QStringList problems;
            QString skipped;
            auditLoadedBorder(QStringLiteral("surfaces/Parametric/s3-moving-plane-%1.json").arg(k), &problems, &skipped);
            if (!problems.isEmpty()) all << QStringLiteral("istante %1: %2").arg(k).arg(problems.join(QStringLiteral("; ")));
            wait(900);
        }
        check(all.isEmpty(), QStringLiteral("S3 Moving Plane col bordo, in quattro istanti -> niente tratteggi, tacche o lati persi%1")
                                 .arg(all.isEmpty() ? QString() : QStringLiteral(": ") + all.join(QStringLiteral(" | "))));
    }
    if (loadSurface(kSphere)) {
        waitBorderProbe();
        check(gl->borderRadius() == 0.0f && !m_mw->editingBorder(),
              QStringLiteral("load -> bordo del preset (nessuno) e bersaglio Surface"));
        const double sphere = borderEffect(50, QStringLiteral("sphere"));
        check(sphere < 0.002, QStringLiteral("sfera (cucitura e poli) -> bordo invisibile (pixel cambiati %1)").arg(pct(sphere)));
        ui->borderThicknessSlider->setValue(0);  wait(300);
    }

    // Nastro di Moebius: la cucitura e' RITORTA (u = 0 combacia con u = 2*pi a
    // v rovesciato) e non va bordata; il bordo vero e' il lato v = +-1, che
    // gira due volte attorno al nastro.
    if (loadSurface(kMobius)) {
        click(ui->radioBorder);
        const double mobius = borderEffect(25, QStringLiteral("mobius"));
        check(mobius > 0.002, QStringLiteral("nastro di Moebius -> bordo visibile (pixel cambiati %1)").arg(pct(mobius)));
        click(ui->radioWF);  wait(300);
        gl->grabFramebuffer().save(m_outDir + QStringLiteral("/border-mobius-wire.png"));
        click(ui->radioBasic);
    }

    // TEXTURE DEL BORDO (dalla Library), sul nastro di Moebius.
    const QString kDisco = QStringLiteral("textures/Procedurals/Shadertoy/Disco Sun Vortex.json");
    if (loadSurface(kMobius)) {
        click(ui->radioBorder);
        ui->borderThicknessSlider->setValue(50);  wait(500);
        const QString surfCode = m_mw->m_scene.surfaceTextureCode;
        const bool surfOn = m_mw->m_scene.surfaceTextureState;
        check(ui->chkBoxTexture->isEnabled() && ui->chkBoxTexture->text() == QLatin1String("Border Texture")
                  && !ui->chkBoxTexture->isChecked(),
              QStringLiteral("Border -> checkbox \"Border Texture\" acceso, texture del bordo spenta"));

        // Checkbox: la scacchiera di default, coi suoi due colori.
        const QImage plain = gl->grabFramebuffer();
        click(ui->chkBoxTexture);  wait(500);
        const double checker = changed(plain, gl->grabFramebuffer());
        check(gl->borderTextureShown() && checker > 0.001 && ui->radioTexColor1->isEnabled(),
              QStringLiteral("checkbox -> scacchiera sul bordo (pixel cambiati %1), Color 1 acceso").arg(pct(checker)));
        const QColor borderCol = gl->borderColor();
        click(ui->radioTexColor1);
        ui->sliderR->setValue(10);  wait(200);
        check(gl->borderTexColor1().red() == 10 && gl->borderColor() == borderCol,
              QStringLiteral("R su Color 1 -> colore 1 della texture del bordo (%1), non il colore del bordo")
                  .arg(gl->borderTexColor1().red()));
        click(ui->chkBoxTexture);  wait(300);
        check(!gl->borderTextureShown() && !gl->borderTextureCode().isEmpty(),
              QStringLiteral("checkbox spento -> texture del bordo nascosta, codice conservato"));
        check(m_mw->m_scene.surfaceTextureCode == surfCode && m_mw->m_scene.surfaceTextureState == surfOn,
              QStringLiteral("checkbox e colori del bordo -> texture della superficie intatta"));

        // La stessa procedurale Shadertoy animata sulla superficie e sul bordo:
        // i simboli dei due script non collidono (lo shader compila, vedi il
        // controllo dal log in fondo).
        click(ui->radioSurface);
        selectTexture(kDisco);
        const QString surfDisco = m_mw->m_scene.surfaceTextureCode;
        click(ui->radioBorder);
        selectTexture(kDisco);
        // Orologi delle texture fermi a un istante fisso per la foto: corrono a
        // tempo reale, e quello del bordo dall'inizio della scena, quindi
        // l'immagine dipendeva da quanto erano durati i passi prima (le
        // compilazioni). Cosi' si confronta fra una build e l'altra.
        gl->setClocksDrivenByRecorder(true);
        gl->m_timeTex = 1.0f;
        gl->m_borderTimeTex = 1.0f;
        gl->update();  wait(200);
        gl->grabFramebuffer().save(m_outDir + QStringLiteral("/border-texture-disco.png"));
        gl->setClocksDrivenByRecorder(false);
        check(gl->borderTextureShown() && gl->borderTextureCode().contains(QLatin1String("mainImage"))
                  && gl->isBorderTextureAnimating()
                  && gl->borderTextureLibName() == QLatin1String("Disco Sun Vortex")
                  && m_mw->m_scene.surfaceTextureCode == surfDisco,
              QStringLiteral("Library col bersaglio Border -> texture animata sul bordo, superficie intatta"));
        QTreeWidgetItem *sel = ui->treeTextures->selectedItems().value(0);
        check(sel && sel->text(0) == QLatin1String("Disco Sun Vortex"),
              QStringLiteral("Library -> evidenziata la texture del bordo (%1)")
                  .arg(sel ? sel->text(0) : QStringLiteral("nessuna")));
        if (m_mw->m_btnStart->text() != QLatin1String("STOP")) click(m_mw->m_btnStart);
        click(m_mw->m_btnStart);
        check(!gl->isBorderTextureAnimating(), QStringLiteral("master STOP -> orologio del bordo fermo"));
        click(m_mw->m_btnStart);
        check(gl->isBorderTextureAnimating(), QStringLiteral("master START -> orologio del bordo di nuovo in moto"));

        // DOCK SCRIPT col bersaglio Border: mostra e comanda la texture del
        // bordo, non quella della superficie.
        setScriptMode(MainWindow::ScriptModeTexture);
        check(ui->txtScriptEditor->toPlainText().trimmed() == gl->borderTextureCode().trimmed()
                  && ui->btnRunCurrentScript->text() == QLatin1String("Stop Border Texture")
                  && ui->btnSaveScript->isEnabled(),
              QStringLiteral("dock Script col bersaglio Border -> texture del bordo, tasto \"%1\"")
                  .arg(ui->btnRunCurrentScript->text()));
        const bool surfMoving = gl->isSurfaceTextureAnimating();
        click(ui->btnRunCurrentScript);
        m_mw->applyAnimationState(true);  wait(200);   // un ricalcolo degli orologi
        check(!gl->isBorderTextureAnimating() && gl->isSurfaceTextureAnimating() == surfMoving
                  && ui->btnRunCurrentScript->text() == QLatin1String("Run Border Texture"),
              QStringLiteral("Stop dal dock -> fermo il solo bordo, anche dopo un ricalcolo degli orologi"));
        click(ui->btnRunCurrentScript);
        check(gl->isBorderTextureAnimating(), QStringLiteral("Run dal dock -> il bordo riparte"));

        // MASTER: il bordo e' un modulo a se'. Texture di superficie ferma dal
        // dock e bordo in moto -> c'e' un modulo spento, quindi START.
        click(ui->radioSurface);
        click(ui->btnRunCurrentScript);   // Stop della texture di superficie
        check(!gl->isSurfaceTextureAnimating() && gl->isBorderTextureAnimating()
                  && m_mw->m_btnStart->text() == QLatin1String("START"),
              QStringLiteral("superficie ferma e bordo in moto -> master START (%1)").arg(masterState()));
        click(m_mw->m_btnStart);           // START accende tutto
        check(gl->isSurfaceTextureAnimating() && gl->isBorderTextureAnimating(),
              QStringLiteral("master START -> superficie e bordo in moto (%1)").arg(masterState()));
        click(ui->radioBorder);
        const QString written = QStringLiteral("return vec3(uv.x, uv.y, 0.5);");
        ui->txtScriptEditor->setPlainText(written);  wait(200);
        // Animata, il tasto dice Stop: il primo clic la ferma, il secondo
        // applica il testo scritto (come per la superficie). La texture di
        // superficie, fermata prima, deve restare ferma.
        click(ui->radioSurface);
        if (ui->btnRunCurrentScript->text().startsWith(QLatin1String("Stop"))) click(ui->btnRunCurrentScript);
        click(ui->radioBorder);
        ui->txtScriptEditor->setPlainText(written);  wait(200);
        if (ui->btnRunCurrentScript->text().startsWith(QLatin1String("Stop"))) click(ui->btnRunCurrentScript);
        click(ui->btnRunCurrentScript);  wait(400);
        check(!gl->isSurfaceTextureAnimating() && ui->btnSaveScript->isEnabled(),
              QStringLiteral("Run dello script del bordo -> la texture di superficie fermata resta ferma, Save acceso"));
        check(gl->borderTextureCode().trimmed() == written && m_mw->m_scene.surfaceTextureCode == surfDisco,
              QStringLiteral("script scritto a mano + Run -> sul bordo, superficie intatta"));
        // Uno script scritto a mano non ha una voce nella Library: l'albero non
        // ne indica nessuna, nemmeno come voce corrente rimasta da prima.
        check(ui->treeTextures->selectedItems().isEmpty() && !ui->treeTextures->currentItem(),
              QStringLiteral("texture del bordo senza voce in Library -> albero senza voce indicata (corrente %1)")
                  .arg(ui->treeTextures->currentItem() ? ui->treeTextures->currentItem()->text(0)
                                                       : QStringLiteral("nessuna")));
        click(ui->radioSurface);
        check(ui->txtScriptEditor->toPlainText().trimmed() != written,
              QStringLiteral("di nuovo Surface -> il dock Script mostra la texture della superficie"));
        click(ui->radioBorder);

        // SAVE TEXTURE dal bordo: codice, colori e inquadratura del BORDO.
        gl->setBorderTexColors(QColor(10, 20, 30), QColor(40, 50, 60));
        gl->setBorderTexTransform(1.5f, QVector2D(0.1f, 0.2f), 30.0f);
        {
            QTemporaryDir tmpTex;
            const QString texPath = tmpTex.path() + QStringLiteral("/textures/border-tex.json");
            m_acceptNextDialog = true;   // la domanda sul messaggio della texture
            m_mw->m_presetSerializer->saveTexture(texPath);
            m_acceptNextDialog = false;
            QFile f(texPath);
            const QJsonObject o = f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object()
                                                              : QJsonObject();
            check(o.value(QStringLiteral("code")).toString().contains(QLatin1String("uv.x, uv.y, 0.5"))
                      && o.value(QStringLiteral("color1")).toString() == QLatin1String("#0a141e")
                      && qAbs(o.value(QStringLiteral("zoom")).toDouble() - 1.5) < 1e-6
                      && qAbs(o.value(QStringLiteral("rotation")).toDouble() - 30.0) < 1e-6,
                  QStringLiteral("Save Texture col bersaglio Border -> codice, colori e inquadratura del bordo (%1)")
                      .arg(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)).left(160)));
        }

        // VISTA 2D del bordo: mostra la SUA texture e regola la SUA inquadratura.
        setScriptMode(MainWindow::ScriptModeTexture);
        check(ui->btnFlatPreview->isEnabled() && ui->btnFlatPreview->text() == QLatin1String("2D Border"),
              QStringLiteral("dock Script col bersaglio Border -> tasto \"%1\" %2")
                  .arg(ui->btnFlatPreview->text(), onOff(ui->btnFlatPreview->isEnabled())));
        click(ui->btnFlatPreview);  wait(400);
        const QImage borderFlat = gl->grabFramebuffer();
        borderFlat.save(m_outDir + QStringLiteral("/border-texture-2d.png"));
        const float surfZoom = gl->globalTexZoom();
        gl->setFlatZoom(2.5f);
        check(gl->flatViewTarget() == 2 && qAbs(gl->borderStyle().texZoom - 2.5f) < 1e-6f
                  && qAbs(gl->globalTexZoom() - surfZoom) < 1e-6f,
              QStringLiteral("vista 2D del bordo -> lo zoom va sulla texture del bordo (%1), non sulla superficie")
                  .arg(gl->borderStyle().texZoom));
        click(ui->radioSurface);  wait(400);
        const QImage surfFlat = gl->grabFramebuffer();
        check(changed(borderFlat, surfFlat) > 0.05,
              QStringLiteral("vista 2D, da Border a Surface -> si vede la texture della superficie (pixel cambiati %1)")
                  .arg(pct(changed(borderFlat, surfFlat))));
        if (ui->btnFlatPreview->isChecked()) click(ui->btnFlatPreview);
        click(ui->radioBorder);
        setScriptMode(MainWindow::ScriptModeSurface);

        // Immagine, poi una texture Ray Marching (rifiutata con un avviso).
        if (selectTexture(QStringLiteral("textures/Images/14.png")))
            check(gl->borderTextureCode().startsWith(QLatin1String("//IMG:")) && gl->borderSamplesImage()
                      && !gl->isBorderTextureAnimating(),
                  QStringLiteral("immagine col bersaglio Border -> immagine sul bordo, ferma"));
        const QString imageCode = gl->borderTextureCode();
        const int popups = m_popupsClosed;
        selectTexture(QStringLiteral("textures/Ray Marching/Materials/Fractal Noise.json"));
        check(gl->borderTextureCode() == imageCode && m_popupsClosed == popups + 1 && !m_mw->implicitMode(),
              QStringLiteral("texture Ray Marching col bersaglio Border -> rifiutata con un avviso, niente cambio di modalita'"));

        // Save e riapertura.
        const LibraryItem saved = m_mw->m_presetSerializer->captureSurfaceState(QStringLiteral("saved"));
        check(saved.borderTexCode == imageCode && saved.borderTexEnabled
                  && LibraryManager::toJson(saved).value(QStringLiteral("border")).toObject().contains(QStringLiteral("texture")),
              QStringLiteral("Save -> texture del bordo nel file"));
        loadSurface(kTorus);
        m_mw->applySurfaceExample(saved);  wait(1500);
        click(ui->radioBorder);
        check(gl->borderTextureCode() == imageCode && gl->borderTextureShown() && ui->chkBoxTexture->isChecked(),
              QStringLiteral("Save riaperto -> immagine sul bordo, checkbox acceso"));

        // FOCUS DELLA LIBRARY IN UN RECORD: ogni bersaglio evidenzia la SUA
        // texture. Superficie con Disco Sun Vortex, bordo con Plasma.
        const QString kPlasma = QStringLiteral("textures/Procedurals/Plasma.json");
        click(ui->radioSurface);
        selectTexture(kDisco);    // il Save Surface riaperto non porta texture
        click(ui->radioBorder);
        selectTexture(kPlasma);
        m_record = QStringLiteral("border-focus");
        const LibraryItem rec = captureSave();
        auto selectedName = [ui]() {
            QTreeWidgetItem *it = ui->treeTextures->selectedItems().value(0);
            QTreeWidgetItem *cur = ui->treeTextures->currentItem();
            return QStringLiteral("selezionata %1, corrente %2")
                .arg(it ? it->text(0) : QStringLiteral("nessuna"), cur ? cur->text(0) : QStringLiteral("nessuna"));
        };
        loadSurface(kTorus);
        m_mw->applyMotionExample(rec);  wait(1500);
        const QString onSurface = selectedName();
        click(ui->radioBorder);
        const QString onBorder = selectedName();
        check(onSurface.startsWith(QLatin1String("selezionata Disco Sun Vortex"))
                  && onBorder.startsWith(QLatin1String("selezionata Plasma")),
              QStringLiteral("record riaperto -> Library su Surface: %1; su Border: %2").arg(onSurface, onBorder));

        // HINT della texture del bordo: la legenda dice di chi sono gli slider
        // ("Border slider", al plurale con piu' costanti), alla scelta in
        // Library e nel record riaperto.
        click(ui->radioBorder);
        selectTexture(QStringLiteral("textures/Procedurals/Fractals/Mandelbrot.json"));
        const QString hPick = m_mw->composedHintText();
        m_record = QStringLiteral("border-hint");
        const LibraryItem recHint = captureSave();
        loadSurface(kTorus);
        m_mw->applyMotionExample(recHint);  wait(1500);
        const QString hLoad = m_mw->composedHintText();
        check(hPick.contains(QLatin1String("Border slider\nF:")) && hLoad.contains(QLatin1String("Border slider\nF:")),
              QStringLiteral("hint della texture del bordo -> scelta: %1 | record riaperto: %2")
                  .arg(QString(hPick).replace(QLatin1Char('\n'), QLatin1String(" / ")),
                       QString(hLoad).replace(QLatin1Char('\n'), QLatin1String(" / "))));
    }

    // Enneper da script: superficie aperta, il bordo si vede. La CPU non sa
    // valutare uno script: il bordo lo costruisce lo shader.
    if (loadSurface(kEnneper)) {
        float r0, g0, b0;
        gl->globalColor(r0, g0, b0);
        click(ui->radioBorder);
        const double open = borderEffect(50, QStringLiteral("enneper"));
        check(open > 0.002, QStringLiteral("Enneper da script (aperta) -> bordo visibile (pixel cambiati %1)").arg(pct(open)));

        ui->sliderR->setValue(0);  wait(200);
        float r1, g1, b1;
        gl->globalColor(r1, g1, b1);
        check(gl->borderColor().red() == 0 && r1 == r0 && g1 == g0 && b1 == b0,
              QStringLiteral("R a 0 col bersaglio Border -> cambia il bordo (rosso %1), non la superficie")
                  .arg(gl->borderColor().red()));
        checkDirty(QStringLiteral("bordo acceso e colorato"), true, false, false);

        // Base / Phong / WireFrame col bersaglio Border: del bordo, non della
        // superficie.
        const int surfMode = m_mw->m_scene.renderMode;
        click(ui->radioPhong);
        check(gl->borderRenderMode() == 1 && m_mw->m_scene.renderMode == surfMode,
              QStringLiteral("Phong col bersaglio Border -> bordo in Phong, superficie invariata (%1, %2)")
                  .arg(gl->borderRenderMode()).arg(m_mw->m_scene.renderMode));
        const QImage solid = gl->grabFramebuffer();
        click(ui->radioWF);  wait(300);
        const double wire = changed(solid, gl->grabFramebuffer());
        gl->grabFramebuffer().save(m_outDir + QStringLiteral("/border-enneper-wire.png"));
        check(gl->borderRenderMode() == 2 && m_mw->m_scene.renderMode == surfMode
                  && ui->btnWireUPlus->isEnabled() && wire > 0.002,
              QStringLiteral("WireFrame col bersaglio Border -> bordo a linee (pixel cambiati %1), superficie invariata, densita' accese")
                  .arg(pct(wire)));
        const int along0 = gl->borderStyle().wireAlong;
        click(ui->btnWireUPlus);
        check(gl->borderStyle().wireAlong == along0 - 1,
              QStringLiteral("Density u + col bersaglio Border -> anelli piu' fitti sul bordo (%1 -> %2)")
                  .arg(along0).arg(gl->borderStyle().wireAlong));
        click(ui->radioSurface);
        check(!ui->radioWF->isChecked() && ui->radioBasic->isChecked() == (surfMode == 0)
                  && !ui->btnWireUPlus->isEnabled(),
              QStringLiteral("ritorno su Surface -> i radio mostrano di nuovo la superficie"));
        click(ui->radioBorder);
        check(ui->radioWF->isChecked(), QStringLiteral("di nuovo Border -> i radio mostrano il wireframe del bordo"));

        // Save Surface -> file -> parser -> load, come l'utente.
        QTemporaryDir tmp;
        const LibraryItem saved = m_mw->m_presetSerializer->captureSurfaceState(QStringLiteral("saved"));
        const QJsonObject json = LibraryManager::toJson(saved);
        check(json.contains(QStringLiteral("border")),
              QStringLiteral("Save -> chiave \"border\" nel file"));
        bool reopened = false;
        if (tmp.isValid()) {
            const QString path = tmp.path() + QStringLiteral("/saved.json");
            QFile f(path);
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                f.write(QJsonDocument(json).toJson());
                f.close();
                loadSurface(kTorus);   // si passa da un'altra scena
                LibraryManager lm;
                const LibraryItem item = lm.parseJson(path, LibraryType::Surface);
                if (!item.name.isEmpty()) {
                    m_mw->applySurfaceExample(item);
                    wait(1500);
                    reopened = true;
                }
            }
        }
        check(reopened && qAbs(gl->borderRadius() - 2.6385f * 0.02f) < 1e-4f && gl->borderColor().red() == 0
                  && ui->borderThicknessSlider->value() == 50 && gl->borderRenderMode() == 2
                  && gl->borderStyle().wireAlong == saved.borderWireAlong,
              QStringLiteral("Save riaperto -> bordo 2.64 rosso 0 in wireframe, slider a 50 (motore %1, rosso %2, slider %3, modo %4)")
                  .arg(gl->borderRadius()).arg(gl->borderColor().red()).arg(ui->borderThicknessSlider->value())
                  .arg(gl->borderRenderMode()));
        checkDirty(QStringLiteral("Save col bordo riaperto"), false, false, false);
    }

    // Senza bordo il file non cambia: nessuna chiave.
    if (loadSurface(kTorus)) {
        const QJsonObject json = LibraryManager::toJson(
            m_mw->m_presetSerializer->captureSurfaceState(QStringLiteral("plain")));
        check(!json.contains(QStringLiteral("border")),
              QStringLiteral("Save senza bordo -> nessuna chiave \"border\""));
    }

    // ANGOLI E 4D: l'Enneper in H3 ha un dominio quadrato (quattro angoli) e
    // w = 0.5 su tutta la superficie. Il bordo era strozzato agli angoli (i tubi
    // dei lati finivano con una sezione piatta) e la superficie lo tagliava a
    // tratti (lo spareggio di profondita' 4D lo faceva solo lei). Immagine da
    // guardare: border-h3-enneper.png.
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/H3/Enneper.json"))) {
        click(ui->radioBorder);
        const double eff = borderEffect(60, QStringLiteral("h3-enneper"));
        check(eff > 0.001, QStringLiteral("Enneper in H3 col bordo -> il bordo si vede (%1 dei pixel)").arg(pct(eff)));
        ui->borderThicknessSlider->setValue(0);  wait(300);
        click(ui->radioSurface);
    }
    // SEZIONE TRASPORTATA: sul bordo u = 8 della Hyperbolic Saddle la
    // direzione verso l'interno e' quasi nulla (tanh satura) e gira di 180
    // gradi dove cos(2v) = 0; quando l'anello la seguiva punto per punto il
    // tubo si strozzava in quei punti. Bordo spesso per vederlo bene, immagine
    // da guardare: border-hyperbolic-saddle.png.
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/H2xR/Hyperbolic Saddle.json"))) {
        click(ui->radioBorder);
        const double eff = borderEffect(70, QStringLiteral("hyperbolic-saddle"));
        check(eff > 0.001, QStringLiteral("Hyperbolic Saddle col bordo spesso -> il bordo si vede (%1 dei pixel)").arg(pct(eff)));
        ui->borderThicknessSlider->setValue(0);  wait(300);
        click(ui->radioSurface);
    }

    // FLUSSO GEODETICO: la mesh e' custom (i vertici sono posizioni, lo shader
    // non sa calcolare il punto in u, v) e il bordo non usciva. Ora i punti
    // dei lati vengono dalla texture dei lati della griglia. Sul nastro di
    // Moebius la cucitura ritorta resta nascosta. Immagini da guardare:
    // border-geodesic-helicoid.png, border-geodesic-mobius.png.
    for (const auto &geo : { std::pair<QString, QString>{ QStringLiteral("Helicoid"), QStringLiteral("helicoid") },
                             std::pair<QString, QString>{ QStringLiteral("Mobius Strip"), QStringLiteral("mobius") } }) {
        if (!loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Geodesic Flows/R3/%1.json").arg(geo.first)))
            continue;
        click(ui->radioBorder);
        const double eff = borderEffect(40, QStringLiteral("geodesic-") + geo.second);
        check(eff > 0.001, QStringLiteral("flusso geodetico %1 col bordo -> il bordo si vede (%2 dei pixel)")
                               .arg(geo.first, pct(eff)));
        ui->borderThicknessSlider->setValue(0);  wait(300);
        click(ui->radioSurface);
    }

    // PIU' MESH, UN BORDO SOLO: le patch del Calabi-Yau si toccano lungo i lati
    // u = 0 e u = pi/2 (meta' lato con una patch, meta' con un'altra, v
    // rovesciato), e il bordo era disegnato attorno a ogni patch. Ora i lati in
    // comune non si disegnano (passata compute dei lati in comune) e resta il
    // contorno della figura, i lati v = +-1. Confronto con la passata spenta;
    // immagini da guardare: border-calabi-yau.png (contorno) e
    // border-calabi-yau-every-edge.png (tutti i lati, com'era).
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Multi Meshes/R4/Calabi-Yau.json"))) {
        click(ui->radioBorder);
        ui->borderThicknessSlider->setValue(0);  wait(600);
        const QImage plain = gl->grabFramebuffer();
        // Il primo fotogramma col bordo appena acceso (shader e pipeline
        // rifatti in quel frame) era quello di tutti i lati: deve essere gia'
        // il contorno.
        ui->borderThicknessSlider->setValue(40);
        const QImage firstFrame = gl->grabFramebuffer();
        wait(600);
        const QImage outline = gl->grabFramebuffer();
        outline.save(m_outDir + QStringLiteral("/border-calabi-yau.png"));
        check(changed(firstFrame, outline) < 0.0005,
              QStringLiteral("Calabi-Yau, primo fotogramma col bordo acceso -> gia' il solo contorno (diverso dai successivi: %1 dei pixel)")
                  .arg(pct(changed(firstFrame, outline))));
        const bool active = gl->sharedEdgesActive();
        gl->m_sharedEdgesOff = true;
        gl->update();  wait(600);
        const QImage everyEdge = gl->grabFramebuffer();
        everyEdge.save(m_outDir + QStringLiteral("/border-calabi-yau-every-edge.png"));
        gl->m_sharedEdgesOff = false;
        gl->update();  wait(300);
        const double shown = changed(plain, outline);
        const double all = changed(plain, everyEdge);
        check(active && shown > 0.001 && shown < 0.8 * all,
              QStringLiteral("Calabi-Yau col bordo -> solo il contorno della figura, non i lati di ogni patch "
                             "(passata %1, contorno %2 dei pixel, tutti i lati %3)")
                  .arg(active ? QStringLiteral("attiva") : QStringLiteral("SPENTA"), pct(shown), pct(all)));
        ui->borderThicknessSlider->setValue(0);  wait(300);
        click(ui->radioSurface);
    }

    // TORI DI HOPF interi: cuciture in u e in v, niente bordo. La griglia e'
    // inclinata lungo la fibra (v entra come v + u) e il test delle celle,
    // con una soglia legata alla diagonale, lasciava le cuciture col bordo.
    // Immagine: border-hopf-tori.png.
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Multi Meshes/S3/Hopf Tori.json"))) {
        click(ui->radioBorder);
        ui->borderThicknessSlider->setValue(0);  wait(600);
        const QImage plain = gl->grabFramebuffer();
        ui->borderThicknessSlider->setValue(40);  wait(800);
        const QImage withBorder = gl->grabFramebuffer();
        withBorder.save(m_outDir + QStringLiteral("/border-hopf-tori.png"));
        const double eff = changed(plain, withBorder);
        check(eff < 0.0005, QStringLiteral("Hopf Tori col bordo -> nessun bordo, i tori sono chiusi (%1 dei pixel)").arg(pct(eff)));
        ui->borderThicknessSlider->setValue(0);  wait(300);
        click(ui->radioSurface);
    }

    // LATI COPERTI su superfici chiuse, niente bordo. Oloid: i lati v = +-1 si
    // ripiegano su se' stessi (stesso punto per w e -w) e i lati w = +-2pi/3
    // sono il segmento in diagonale; Wound Sphere: v = +-pi/2 avvolgono cinque
    // volte lo stesso cerchio; Heisenberg Sphere: i lati u ai poli sono
    // anellini di raggio 0.01 (forellini, trattati come poli). Immagini:
    // border-oloid.png, border-wound-sphere.png, border-heisenberg-sphere.png.
    for (const auto &c : { std::pair<QString, QString>{ QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Oloid.json"),
                                                        QStringLiteral("oloid") },
                           std::pair<QString, QString>{ QStringLiteral("surfaces/Parametric/Surfaces/Equations/S3/Wound Sphere.json"),
                                                        QStringLiteral("wound-sphere") },
                           std::pair<QString, QString>{ QStringLiteral("surfaces/Parametric/Surfaces/Equations/NIL/Heisenberg Sphere.json"),
                                                        QStringLiteral("heisenberg-sphere") } }) {
        if (!loadSurface(c.first)) continue;
        click(ui->radioBorder);
        ui->borderThicknessSlider->setValue(0);  wait(600);
        const QImage plain = gl->grabFramebuffer();
        ui->borderThicknessSlider->setValue(40);  wait(600);
        const QImage withBorder = gl->grabFramebuffer();
        withBorder.save(m_outDir + QStringLiteral("/border-") + c.second + QStringLiteral(".png"));
        const double eff = changed(plain, withBorder);
        check(eff < 0.0005, QStringLiteral("%1 col bordo -> nessun bordo, la superficie e' chiusa (%2 dei pixel)")
                                .arg(c.second, pct(eff)));
        ui->borderThicknessSlider->setValue(0);  wait(300);
        click(ui->radioSurface);
    }

    // INCOLLATURA NON COPERTA, il controllo dell'audit (10-17): due semipiani
    // (Meshes = 2) con l'orlo v = 0 in comune, a 20 gradi uno dall'altro. La
    // passata copre l'orlo comune solo se le falde si separano di almeno 60
    // gradi: a 20 resta disegnato lungo la piega e l'audit deve dirlo; a 90 e'
    // coperto e l'audit tace. Nella libreria non ci sono casi cosi': senza
    // questa prova il controllo potrebbe non vedere niente senza che ce ne
    // accorgiamo.
    if (loadSurface(kTorus)) {
        for (const auto &c : { std::pair<const char *, bool>{ "0.35", true }, { "1.5708", false } }) {
            const QString angle = QString::fromLatin1(c.first);
            ui->lineX->setPlainText(QStringLiteral("u/3.0 - 1.0"));
            ui->lineY->setPlainText(QStringLiteral("v/6.0*cos(%1*mesh)").arg(angle));
            ui->lineZ->setPlainText(QStringLiteral("v/6.0*sin(%1*mesh)").arg(angle));
            wait(300);
            applyEquationEdit(ui->lineX);
            typeInField(ui->lineMeshCount, QStringLiteral("2"));
            pressEnter(ui->lineMeshCount);
            wait(600);
            QStringList problems;
            QString skipped;
            auditLoadedBorder(QStringLiteral("surfaces/Parametric/synthetic/crease-%1.json").arg(angle), &problems, &skipped);
            const QStringList glued = problems.filter(QStringLiteral("INCOLLATURA"));
            const bool onCrease = !glued.isEmpty()
                && glued.filter(QStringLiteral("v=vmin")).size() == glued.size();
            check(gl->meshPartCount() == 2 && (c.second ? onCrease : glued.isEmpty()),
                  QStringLiteral("due semipiani incollati a %1 rad -> audit %2 (parti %3; %4)")
                      .arg(angle, c.second ? QStringLiteral("segnala l'incollatura non coperta sull'orlo comune")
                                           : QStringLiteral("non segnala incollature"))
                      .arg(gl->meshPartCount())
                      .arg(problems.isEmpty() ? QStringLiteral("nessun problema") : problems.join(QStringLiteral("; "))));
        }
        m_discardOnPrompt = true;
    }

    // TRATTI COPERTI: le tre fasce dell'Octahedron Bands si incrociano, e
    // l'orlo di ciascuna passa dentro le altre due. Prima il bordo seguiva
    // l'orlo di ogni fascia anche li'; ora quei tratti non si disegnano (il
    // fragment li scarta) e resta il contorno dell'unione. Confronto col
    // test del vertex, che vede solo i lati interi; immagini da guardare:
    // border-octahedron-bands.png e border-octahedron-bands-every-edge.png.
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Multi Meshes/Octahedron Bands.json"))) {
        click(ui->radioBorder);
        ui->borderThicknessSlider->setValue(0);  wait(600);
        const QImage plain = gl->grabFramebuffer();
        ui->borderThicknessSlider->setValue(40);  wait(800);
        const QImage outline = gl->grabFramebuffer();
        outline.save(m_outDir + QStringLiteral("/border-octahedron-bands.png"));
        // Il discard dei tratti coperti sta SOLO nel fragment del bordo, con
        // pipeline proprie: in quello della superficie spegnerebbe lo scarto
        // anticipato dei frammenti nascosti sulle GPU a tessere.
        const bool surfaceCut = gl->createFragmentShaderSource(gl->m_customFragmentCode).contains(QLatin1String("#define HAS_BORDER"));
        const bool borderCut = gl->createFragmentShaderSource(gl->m_customFragmentCode, true).contains(QLatin1String("#define HAS_BORDER"));
        check(!surfaceCut && borderCut && gl->m_borderPipelineOpaque && gl->m_borderPipelineWire,
              QStringLiteral("bordo acceso -> discard solo nel fragment del bordo, pipeline proprie "
                             "(superficie %1, bordo %2, pipeline %3/%4)")
                  .arg(surfaceCut ? QStringLiteral("CON discard") : QStringLiteral("senza discard"),
                       borderCut ? QStringLiteral("con discard") : QStringLiteral("SENZA discard"),
                       gl->m_borderPipelineOpaque ? QStringLiteral("opaca") : QStringLiteral("NESSUNA opaca"),
                       gl->m_borderPipelineWire ? QStringLiteral("linee") : QStringLiteral("NESSUNA a linee")));
        gl->m_sharedEdgesOff = true;
        gl->update();  wait(600);
        const QImage everyEdge = gl->grabFramebuffer();
        everyEdge.save(m_outDir + QStringLiteral("/border-octahedron-bands-every-edge.png"));
        gl->m_sharedEdgesOff = false;
        gl->update();  wait(300);
        const double shown = changed(plain, outline);
        const double all = changed(plain, everyEdge);
        check(shown > 0.001 && shown < 0.9 * all,
              QStringLiteral("Octahedron Bands col bordo -> niente bordo dove le fasce si incrociano "
                             "(contorno %1 dei pixel, tutti gli orli %2)").arg(pct(shown), pct(all)));
        ui->borderThicknessSlider->setValue(0);  wait(300);
        click(ui->radioSurface);
    }

    // FLUSSO GEODETICO: il test dei lati coperti lo fa la CPU sulla mesh
    // disegnata (GLWidget::setBorderEdges, riga 8 texel 1 della texture dei
    // lati). Plucker Conoid in H3: le ultime traiettorie ripercorrono le prime,
    // i lati u stanno dentro la superficie e si vedevano come linee che la
    // attraversano -> nascosti; il contorno (lati v) resta. Kruskal: si disegna
    // la fascia delle traiettorie non congelate e il bordo, che seguiva la
    // griglia intera, restava staccato -> lati v sull'orlo della fascia, lati u
    // cuciti. Immagini: border-geodesic-plucker.png, border-geodesic-kruskal.png.
    for (const auto &c : { std::pair<QString, QString>{ QStringLiteral("surfaces/Parametric/Surfaces/Geodesic Flows/H3/Plucker Conoid.json"),
                                                        QStringLiteral("plucker") },
                           std::pair<QString, QString>{ QStringLiteral("surfaces/Parametric/Surfaces/Geodesic Flows/Black Holes/Kruskal.json"),
                                                        QStringLiteral("kruskal") } }) {
        if (!loadSurface(c.first)) continue;
        click(ui->radioBorder);
        ui->borderThicknessSlider->setValue(40);  wait(800);
        gl->grabFramebuffer().save(m_outDir + QStringLiteral("/border-geodesic-") + c.second + QStringLiteral(".png"));
        QString flags = QStringLiteral("nessuna texture dei lati");
        bool ok = false;
        if (gl->m_borderEdgeWidth > 0) {
            const float *info = gl->m_borderEdgeData.data() + size_t(8) * gl->m_borderEdgeWidth * 4;
            flags = QStringLiteral("%1 %2 %3 %4").arg(info[4]).arg(info[5]).arg(info[6]).arg(info[7]);
            ok = info[4] == 0.0f && info[5] == 0.0f && info[6] == 1.0f && info[7] == 1.0f;
        }
        check(ok, QStringLiteral("%1 geodetico col bordo -> lati v disegnati, lati u nascosti (coperti: %2)")
                      .arg(c.second, flags));
        ui->borderThicknessSlider->setValue(0);  wait(300);
        click(ui->radioSurface);
    }

    // LATI COPERTI letti dalla GPU (auditLoadedBorder; il giro su tutta la
    // libreria e' --scenario-only border-audit). I casi che l'hanno rotta:
    //  - Hyperbolic Saddle (screenshot dell'utente del 10-16): orlo u = 8 a
    //    trattini dove cos(2v) = 0 -- celle della stessa falda prese per un
    //    altro foglio perche' il test guardava il loro centro;
    //  - Enneper in H3, Richmond Polar: tacche dove l'orlo ATTRAVERSA l'altra
    //    falda (a 10 gradi nell'Enneper) senza giacervi;
    //  - Mobius Band in H3, Dini's Spiral, Hyperbolic Helicoid, Twisted Bands:
    //    tratteggio a passo di cella;
    //  - Torus Noise, Cuspid Koranyi Sphere: cuciture col bordo (rumore;
    //    superficie che degenera nell'asse);
    //  - Spiral Shell: tacche negli angoli, sui poli (entrambi nell'origine);
    //  - Twisted Torus Ribbon (flusso geodetico, test sulla CPU): la prima
    //    traiettoria, gemella dell'ultima, col bordo -- l'ultima colonna non
    //    entrava mai fra i candidati;
    // e quelli in cui il lato coperto c'e' davvero e deve restare nascosto o
    // tagliato: Octahedron Bands, Calabi-Yau, Hopf Tori, Oloid, Wound Sphere.
    for (const char *rel : { "Surfaces/Equations/H2xR/Hyperbolic Saddle", "Surfaces/Equations/H3/Enneper",
                             "Surfaces/Equations/R3/Richmond Polar", "Surfaces/Equations/H3/Mobius Band",
                             "Surfaces/Equations/R3/Dini's Spiral", "Surfaces/Equations/R3/Hyperbolic Helicoid",
                             "Surfaces/Multi Meshes/Twisted Bands", "Surfaces/Equations/R3/Torus Noise",
                             "Surfaces/Equations/NIL/Cuspid Koranyi Sphere", "Surfaces/Equations/R3/Spiral Shell",
                             "Surfaces/Geodesic Flows/R3/Twisted Torus Ribbon",
                             "Surfaces/Multi Meshes/Octahedron Bands", "Surfaces/Multi Meshes/R4/Calabi-Yau",
                             "Surfaces/Multi Meshes/S3/Hopf Tori", "Surfaces/Equations/R3/Oloid",
                             "Surfaces/Equations/S3/Wound Sphere" }) {
        const QString path = QStringLiteral("surfaces/Parametric/%1.json").arg(QString::fromUtf8(rel));
        if (!loadSurface(path)) continue;
        QStringList problems;
        QString skipped;
        if (!auditLoadedBorder(path, &problems, &skipped)) {
            check(false, QStringLiteral("%1: lati coperti non controllabili (%2)").arg(path, skipped));
            continue;
        }
        check(problems.isEmpty(), QStringLiteral("%1 col bordo -> lati coperti senza difetti%2")
                                      .arg(path, problems.isEmpty() ? QString()
                                                                    : QStringLiteral(": ") + problems.join(QStringLiteral("; "))));
    }

    // Ray Marching: il bordo non esiste, il radio si spegne e il bersaglio
    // torna su Surface. Su una superficie aperta, dove il radio e' acceso.
    if (loadSurface(kEnneper)) {
        waitBorderProbe();
        click(ui->radioBorder);
        m_discardOnPrompt = true;
        ui->tabModeSelector->setCurrentIndex(1);  wait(1500);
        m_discardOnPrompt = false;
        check(!ui->radioBorder->isEnabled() && !m_mw->editingBorder() && gl->borderRadius() == 0.0f,
              QStringLiteral("Ray Marching -> radio Border spento, bersaglio Surface, nessun bordo"));
        m_discardOnPrompt = true;
        ui->tabModeSelector->setCurrentIndex(0);  wait(1500);
        m_discardOnPrompt = false;
        waitBorderProbe();
        // Tornando, la scheda parametrica riparte dalla superficie di default
        // (il toro, chiuso): il radio segue la sonda.
        const GLWidget::BorderAvailability back = gl->borderAvailability();
        check(back != GLWidget::BorderAvailability::Unknown
                  && ui->radioBorder->isEnabled() == (back == GLWidget::BorderAvailability::Visible),
              QStringLiteral("di nuovo Parametric -> radio Border secondo la superficie (%1, radio %2)")
                  .arg(back == GLWidget::BorderAvailability::Visible ? QStringLiteral("aperta")
                       : back == GLWidget::BorderAvailability::None ? QStringLiteral("chiusa") : QStringLiteral("sconosciuta"),
                       ui->radioBorder->isEnabled() ? QStringLiteral("acceso") : QStringLiteral("spento")));
    }
}

// Difetti cercati lato per lato, sui flag DOPO il filtro degli shader (un
// campione scoperto fra due coperti conta come coperto, borderCoveredAt):
//  - TRATTEGGIO: su un lato disegnato, piu' tratti coperti brevi (lo
//    screenshot dell'utente del 10-16: orli a trattini);
//  - TACCA: un tratto coperto breve isolato su un lato disegnato, dove l'orlo
//    attraversa un altro foglio senza giacervi;
//  - CUCITURA COL BORDO: il lato coincide col lato opposto (controllo
//    indipendente dalla passata) ma si disegna;
//  - LATO PERSO: il vertex nasconde il lato intero (colonna del lato) ma
//    qualche campione lontano dai capi e' scoperto: un bordo vero sparisce
//    (o il contrario: un lato coperto disegnato).
// Restano border-audit/<percorso>.png e .bin (tabella delle parti, flag e
// campioni, per l'analisi fuori dall'app: formato qui sotto).
bool ScenarioTest::auditLoadedBorder(const QString &rel, QStringList *problems, QString *skipped)
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    const QString dir = m_outDir + QStringLiteral("/border-audit");
    QDir().mkpath(dir);
    constexpr int N = GLWidget::kSharedEdgeSamples;
    constexpr int G = GLWidget::kSharedEdgeGrid;
    constexpr int partVec4 = GLWidget::kSharedEdgePartVec4;
    static const char *kSide[4] = { "v=vmin", "v=vmax", "u=umin", "u=umax" };
    QString tag = rel;
    tag.remove(QStringLiteral("surfaces/Parametric/")).remove(QStringLiteral(".json")).replace(QLatin1Char('/'), QLatin1Char('_'));
    if (m_mw->implicitMode()) {
        *skipped = QStringLiteral("ray marching, niente bordo");
        return false;
    }
    // Prima di accendere il bordo: la sonda (GLWidget::borderAvailability) e
    // il radio Border, spento sulle superfici chiuse. Piu' sotto si confronta
    // con quello che il bordo fa davvero, acceso.
    waitBorderProbe();
    const GLWidget::BorderAvailability probe = gl->borderAvailability();
    const bool radioOn = ui->radioBorder->isEnabled();
    if (probe == GLWidget::BorderAvailability::None && radioOn)
        *problems << QStringLiteral("superficie chiusa per la sonda ma radio Border acceso");
    if (probe != GLWidget::BorderAvailability::None && !radioOn)
        *problems << QStringLiteral("radio Border spento ma la sonda non dice chiusa");
    if (radioOn) {
        ui->radioBorder->click();  wait(200);
    }
    // Lo slider accende il bordo anche col radio spento: e' cio' che fa un
    // preset salvato col bordo, e si controlla che li' non si veda nulla.
    ui->borderThicknessSlider->setValue(40);  wait(900);
    auto probeAgrees = [&](bool anyVisible) {
        // Su una superficie animata la sonda guarda l'animazione intera (resta
        // acceso dalla prima apertura): non si confronta con un istante.
        if (probe == GLWidget::BorderAvailability::Unknown || gl->m_surfaceAnimating) return;
        if ((probe == GLWidget::BorderAvailability::Visible) != anyVisible)
            *problems << QStringLiteral("la sonda a bordo spento dice %1, il bordo acceso %2")
                             .arg(probe == GLWidget::BorderAvailability::Visible ? QStringLiteral("aperta") : QStringLiteral("chiusa"),
                                  anyVisible ? QStringLiteral("ha lati visibili") : QStringLiteral("non ha lati visibili"));
    };
    gl->grabFramebuffer().save(dir + QLatin1Char('/') + tag + QStringLiteral(".png"));
    auto off = [&] {
        ui->borderThicknessSlider->setValue(0);  wait(200);
        ui->radioSurface->click();  wait(200);
    };
    if (gl->engine->isTubeModeActive()) {
        *skipped = QStringLiteral("tubo, niente bordo da controllare (solo immagine)");
        off();
        return false;
    }
    if (gl->m_isCustomMesh) {
        // Flusso geodetico: i lati coperti li decide la CPU per lato intero
        // (GLWidget::setBorderEdges). Si controlla che un lato che coincide col
        // lato opposto della mesh disegnata (cucitura) non resti disegnato.
        const int width = gl->m_borderEdgeWidth;
        if (width <= 0) {
            *problems << QStringLiteral("mesh custom senza texture dei lati");
            off();
            return true;
        }
        const float *data = gl->m_borderEdgeData.data();
        const float *info = data + size_t(8) * width * 4;
        const int numU = int(info[0] + 0.5f), numV = int(info[1] + 0.5f);
        auto pt = [&](int row, int k) {
            const float *q = data + (size_t(row) * width + k) * 4;
            return QVector4D(q[0], q[1], q[2], q[3]);
        };
        bool anyVisible = false;
        for (int side = 0; side < 4; ++side) {
            if (info[4 + side] < 0.5f) anyVisible = true;
            const int n = (side < 2 ? numU : numV);
            int straight = 0, twisted = 0;
            for (int k = 0; k <= n; ++k) {
                const QVector4D P = pt(2 * side, k);
                const float t = 1e-3f * std::max(1.0f, P.length());
                if ((pt(2 * (side ^ 1), k) - P).length() < t) ++straight;
                if ((pt(2 * (side ^ 1), n - k) - P).length() < t) ++twisted;
            }
            if (std::max(straight, twisted) > (n + 1) * 9 / 10 && info[4 + side] < 0.5f)
                *problems << QStringLiteral("%1 CUCITURA col bordo (mesh custom)").arg(QString::fromLatin1(kSide[side]));
        }
        probeAgrees(anyVisible);
        off();
        return true;
    }
    const int before = gl->m_sharedEdgeReadbacks;
    gl->m_sharedEdgeReadbackRequested = true;
    gl->update();
    for (int k = 0; k < 40 && gl->m_sharedEdgeReadbacks < before + 2; ++k) wait(50);
    gl->m_sharedEdgeReadbackRequested = false;
    if (gl->m_sharedEdgeReadbacks < before + 2) {
        *problems << QStringLiteral("passata dei lati coperti non attiva o lettura dalla GPU non arrivata");
        off();
        return true;
    }
    const QByteArray flags = gl->m_sharedEdgeFlagsResult.data;
    const QByteArray samples = gl->m_sharedEdgeSamplesResult.data;
    const std::vector<QVector4D> table = gl->m_sharedEdgeTable;
    const int count = table.empty() ? 0 : int(table[0].x() + 0.5f);
    const int height = 4 * GLWidget::kSharedEdgeMaxParts;
    const int bpl = flags.size() / height;
    if (count < 1 || bpl < (N + 2) * 4 || samples.size() < qsizetype(count) * partVec4 * 16) {
        *problems << QStringLiteral("dati della GPU incompleti (parti %1, flag %2 byte, campioni %3 byte)")
                         .arg(count).arg(flags.size()).arg(samples.size());
        off();
        return true;
    }
    const QVector4D *S = reinterpret_cast<const QVector4D *>(samples.constData());
    auto edgeSample = [&](int part, int side, int m) { return S[part * partVec4 + (side * (N + 1) + m) * 2]; };
    auto raw = [&](int mesh, int side, int m) {
        return quint8(flags.at((mesh * 4 + side) * bpl + m * 4)) > 127;
    };

    // Dati grezzi: "SEBA", parti, N, G, poi per parte (dominio, mesh), per
    // parte e lato N + 1 byte di flag, poi i campioni (partVec4 vec4 per parte).
    QFile bin(dir + QLatin1Char('/') + tag + QStringLiteral(".bin"));
    if (bin.open(QIODevice::WriteOnly)) {
        const qint32 head[4] = { 0x41424553, count, N, G };
        bin.write(reinterpret_cast<const char *>(head), sizeof(head));
        bin.write(reinterpret_cast<const char *>(table.data() + 1), qint64(2 * count * sizeof(QVector4D)));
        for (int p = 0; p < count; ++p) {
            const int mesh = int(table[2 + 2 * p].x() + 0.5f);
            for (int side = 0; side < 4; ++side) {
                QByteArray row(N + 1, 0);
                for (int m = 0; m <= N; ++m) row[m] = raw(mesh, side, m) ? 1 : 0;
                bin.write(row);
            }
        }
        bin.write(samples.constData(), qint64(count) * partVec4 * 16);
    }

    // Ingombro e lunghezza di ogni lato, per l'incollatura non coperta (sotto).
    std::vector<QVector4D> boxLo(size_t(count) * 4), boxHi(size_t(count) * 4);
    std::vector<float> sideLen(size_t(count) * 4, 0.0f);
    for (int q = 0; q < count; ++q) {
        for (int t = 0; t < 4; ++t) {
            QVector4D lo = edgeSample(q, t, 0), hi = lo;
            for (int k = 1; k <= N; ++k) {
                const QVector4D v = edgeSample(q, t, k);
                for (int c = 0; c < 4; ++c) {
                    lo[c] = std::min(lo[c], v[c]);
                    hi[c] = std::max(hi[c], v[c]);
                }
                sideLen[q * 4 + t] += (v - edgeSample(q, t, k - 1)).length();
            }
            boxLo[q * 4 + t] = lo;
            boxHi[q * 4 + t] = hi;
        }
    }
    // Distanza di P dalla polilinea del lato (q, t), saltando i segmenti
    // skipFrom..skipTo (sullo stesso lato, il tratto attorno al campione).
    auto chainDistance = [&](int q, int t, const QVector4D &P, int skipFrom, int skipTo) {
        float best = std::numeric_limits<float>::max();
        for (int k = 0; k < N; ++k) {
            if (k >= skipFrom && k <= skipTo) continue;
            const QVector4D a = edgeSample(q, t, k), d = edgeSample(q, t, k + 1) - a;
            const float dd = QVector4D::dotProduct(d, d);
            const float x = dd > 1e-30f ? std::clamp(QVector4D::dotProduct(P - a, d) / dd, 0.0f, 1.0f) : 0.0f;
            best = std::min(best, (a + x * d - P).length());
        }
        return best;
    };

    bool anyVisible = false;
    for (int p = 0; p < count; ++p) {
        const int mesh = int(table[2 + 2 * p].x() + 0.5f);
        for (int side = 0; side < 4; ++side) {
            std::vector<char> eff(N + 1);
            for (int m = 0; m <= N; ++m)
                eff[m] = raw(mesh, side, m)
                         || (raw(mesh, side, std::max(m - 1, 0)) && raw(mesh, side, std::min(m + 1, N)));
            float len = 0.0f;
            for (int m = 0; m < N; ++m) len += (edgeSample(p, side, m + 1) - edgeSample(p, side, m)).length();
            const float tol = 1e-3f * std::max(1.0f, edgeSample(p, side, N / 2).length());
            if (len < tol) continue;   // polo: coperto per intero, giusto
            // Nascosto per intero dal vertex: l'ultima colonna (quinta passata).
            const bool hidden = raw(mesh, side, N + 1);
            if (!hidden) anyVisible = true;
            // Lontano dai capi (16 campioni, come la quinta passata).
            int uncovered = 0;
            for (int m = 16; m <= N - 16; ++m) uncovered += eff[m] ? 0 : 1;
            const QString where = (count > 1 ? QStringLiteral("parte %1 ").arg(p) : QString())
                                  + QString::fromLatin1(kSide[side]);
            // Controllo indipendente dalla passata: il lato coincide col lato
            // opposto della stessa parte, diritto o ritorto (cucitura del toro,
            // del nastro di Moebius), quasi ovunque -> non e' un bordo.
            const int opp = side ^ 1;
            int straight = 0, twisted = 0;
            for (int m = 0; m <= N; ++m) {
                const QVector4D P = edgeSample(p, side, m);
                const float t = 1e-3f * std::max(1.0f, P.length());
                if ((edgeSample(p, opp, m) - P).length() < t) ++straight;
                if ((edgeSample(p, opp, N - m) - P).length() < t) ++twisted;
            }
            const bool seam = std::max(straight, twisted) > (N + 1) * 9 / 10;
            if (seam && !hidden) {
                *problems << QStringLiteral("%1 CUCITURA col bordo (coincide col lato opposto %2)")
                                 .arg(where, straight >= twisted ? QStringLiteral("diritto") : QStringLiteral("ritorto"));
                continue;
            }
            // La colonna del lato deve dire cio' che dicono i campioni: nascosto
            // se e solo se lontano dai capi non c'e' nulla di scoperto.
            if (hidden != (uncovered == 0))
                *problems << QStringLiteral("%1 %2 per intero ma %3 campioni scoperti lontano dai capi")
                                 .arg(where, hidden ? QStringLiteral("nascosto") : QStringLiteral("disegnato"))
                                 .arg(uncovered);
            if (hidden) continue;
            // Tratti coperti di un lato disegnato: [inizio, fine].
            std::vector<std::pair<int, int>> runs;
            for (int m = 0; m <= N; ++m) {
                if (!eff[m]) continue;
                int e = m;
                while (e < N && eff[e + 1]) ++e;
                runs.push_back({ m, e });
                m = e;
            }
            int shortRuns = 0;
            QStringList shown;
            for (const auto &r : runs) {
                const bool atEnd = r.first == 0 || r.second == N;
                if (!atEnd && r.second - r.first + 1 <= 8) ++shortRuns;
                if (shown.size() < 6) shown << QStringLiteral("%1-%2").arg(r.first).arg(r.second);
            }
            if (shortRuns >= 3)
                *problems << QStringLiteral("%1 TRATTEGGIO: %2 tratti coperti brevi su %3 (%4%5)")
                                 .arg(where).arg(shortRuns).arg(runs.size()).arg(shown.join(QLatin1Char(' ')),
                                      runs.size() > 6 ? QStringLiteral(" ...") : QString());
            else if (shortRuns > 0)
                *problems << QStringLiteral("%1 tacca: %2 tratti coperti brevi (%3)")
                                 .arg(where).arg(shortRuns).arg(shown.join(QLatin1Char(' ')));

            // INCOLLATURA NON COPERTA (10-17, al posto di una regola generale
            // nello shader): un tratto disegnato che corre su un altro orlo --
            // un lato adiacente, lo stesso lato piu' in la', l'orlo di
            // un'altra parte -- per piu' di 60 tolleranze. La passata copre
            // l'incollatura col lato opposto della stessa parte a qualunque
            // angolo, le altre solo se le falde si separano di almeno 60
            // gradi: sotto, il bordo resta lungo una piega. Nella libreria non
            // ce n'erano (124 preset: i contatti sui tratti disegnati stavano
            // tutti sotto le 31 tolleranze -- punte di Kuen e Dini, un
            // incrocio sul Calabi-Yau 3D); un preset nuovo che ci cade lo
            // segnala l'audit, e la regola si fa su quel caso.
            const QVector4D myLo = boxLo[p * 4 + side], myHi = boxHi[p * 4 + side];
            const float margin = 2e-3f * std::max({ 1.0f, myLo.length(), myHi.length() });
            for (int q = 0; q < count; ++q) {
                for (int t = 0; t < 4; ++t) {
                    const int e = q * 4 + t;
                    if (sideLen[e] < 1e-3f) continue;   // polo
                    bool farAway = false;
                    for (int c = 0; c < 4 && !farAway; ++c)
                        farAway = boxLo[e][c] > myHi[c] + margin || boxHi[e][c] < myLo[c] - margin;
                    if (farAway) continue;
                    const bool self = q == p && t == side;
                    float arc = 0.0f, longest = 0.0f;
                    int from = -1, bestFrom = 0, bestTo = 0;
                    for (int m = 0; m <= N; ++m) {
                        const QVector4D P = edgeSample(p, side, m);
                        const float tm = 1e-3f * std::max(1.0f, P.length());
                        const bool on = !eff[m] && chainDistance(q, t, P, self ? m - 8 : 1, self ? m + 8 : 0) < tm;
                        if (!on) {
                            from = -1;
                            continue;
                        }
                        if (from < 0) {
                            from = m;
                            arc = 0.0f;
                        } else {
                            arc += (P - edgeSample(p, side, m - 1)).length();
                        }
                        if (arc > longest) {
                            longest = arc;
                            bestFrom = from;
                            bestTo = m;
                        }
                    }
                    if (longest > 60.0f * tol)
                        *problems << QStringLiteral("%1 INCOLLATURA non coperta: campioni %2-%3 disegnati corrono su %4 "
                                                    "per %5 tolleranze")
                                         .arg(where).arg(bestFrom).arg(bestTo)
                                         .arg(self ? QStringLiteral("se' stesso piu' in la'")
                                                   : (count > 1 ? QStringLiteral("parte %1 ").arg(q) : QString())
                                                         + QString::fromLatin1(kSide[t]))
                                         .arg(qRound(longest / tol));
                }
            }
        }
    }
    probeAgrees(anyVisible);
    off();
    return true;
}

void ScenarioTest::waitBorderProbe()
{
    GLWidget *gl = m_mw->ui->glWidget;
    // La sonda parte 400 ms dopo che la geometria si ferma; poi compila (la
    // prima volta), gira e rilegge i flag in un frame successivo. Il segnale al
    // dock va in coda: un ultimo giro di eventi.
    for (int k = 0; k < 80; ++k) {
        if (gl->m_isCustomMesh) break;
        if (!gl->m_borderProbeReading && !gl->m_borderProbeArmed && !gl->m_borderProbeTimer->isActive()
            && !gl->m_borderProbeKey.isEmpty() && gl->m_borderProbeKey == gl->m_borderProbePending)
            break;
        wait(50);
    }
    wait(100);
}

void ScenarioTest::runStepsScenarios()
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Steps e Ray Steps oltre mille dal campo =="));
    auto typeSteps = [&](const QString &text) {
        ui->lineSteps->setText(text);
        emit ui->lineSteps->editingFinished();
        wait(900);
    };
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) {
        const int limit = m_mw->stepsLimit();
        typeSteps(QStringLiteral("1500"));
        check(limit >= 1500 && m_mw->m_scene.steps == 1500 && ui->stepSlider->value() == 1500
                  && ui->stepSlider->maximum() == 1500 && gl->getEngine()->getNumU() == 1500,
              QStringLiteral("toro, campo Steps 1500 -> slider allargato fino a 1500, mesh a 1500 "
                             "(tetto %1, slider %2 su %3, motore %4)")
                  .arg(limit).arg(ui->stepSlider->value()).arg(ui->stepSlider->maximum())
                  .arg(gl->getEngine()->getNumU()));
        ui->stepSlider->setValue(1200);  emit ui->stepSlider->sliderReleased();  wait(900);
        check(m_mw->m_scene.steps == 1200 && ui->stepSlider->maximum() == 1500,
              QStringLiteral("slider trascinato a 1200 -> il fondo corsa scritto resta 1500, come le costanti (%1 su %2)")
                  .arg(m_mw->m_scene.steps).arg(ui->stepSlider->maximum()));
        typeSteps(QStringLiteral("600"));
        check(m_mw->m_scene.steps == 600 && ui->stepSlider->value() == 600 && ui->stepSlider->maximum() == 1000,
              QStringLiteral("campo Steps 600 -> slider di nuovo fino a mille (%1 su %2)")
                  .arg(ui->stepSlider->value()).arg(ui->stepSlider->maximum()));
        typeSteps(QStringLiteral("999999"));
        check(m_mw->m_scene.steps == limit && ui->lineSteps->text() == QString::number(limit),
              QStringLiteral("campo Steps 999999 -> tagliato al tetto %1 ('%2')").arg(limit).arg(ui->lineSteps->text()));
        typeSteps(QStringLiteral("1200"));
        // Un controllo delle dipendenze (scrivere un'equazione) non lo riporta a mille.
        m_mw->checkParametricDependency();  wait(300);
        check(m_mw->m_scene.steps == 1200 && ui->stepSlider->value() == 1200,
              QStringLiteral("Steps 1200, poi controllo delle dipendenze -> resta 1200 (%1)").arg(m_mw->m_scene.steps));
        typeSteps(QStringLiteral("100"));
    }
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Multi Meshes/Torus Necklace.json"))) {
        typeSteps(QStringLiteral("1500"));
        check(m_mw->m_scene.steps == 1000 && ui->stepSlider->maximum() == 1000,
              QStringLiteral("Torus Necklace (%1 mesh), campo Steps 1500 -> mille, il tetto dei punti (%2)")
                  .arg(gl->getEngine()->getMeshParts().size()).arg(m_mw->m_scene.steps));
    }
    if (loadRecord(QString::fromLatin1(kImplicitRecord))) {
        typeSteps(QStringLiteral("1500"));
        check(m_mw->m_scene.steps == 1500 && ui->stepSlider->maximum() == 1500 && gl->m_raySteps == 1500,
              QStringLiteral("Ray Marching, campo Ray Steps 1500 -> slider allargato, motore a 1500 (%1, %2)")
                  .arg(m_mw->m_scene.steps).arg(gl->m_raySteps));
        typeSteps(QStringLiteral("999999"));
        check(m_mw->m_scene.steps == GLWidget::kRayStepsMax && gl->m_raySteps == GLWidget::kRayStepsMax,
              QStringLiteral("Ray Marching, campo Ray Steps 999999 -> il tetto del ciclo %1 (%2)")
                  .arg(GLWidget::kRayStepsMax).arg(m_mw->m_scene.steps));
        typeSteps(QStringLiteral("400"));
        check(m_mw->m_scene.steps == 400 && ui->stepSlider->maximum() == 1000,
              QStringLiteral("Ray Marching, campo Ray Steps 400 -> slider di nuovo fino a mille (%1)")
                  .arg(ui->stepSlider->maximum()));
    }
}

void ScenarioTest::runHiResProbeScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Sonda: rendering fuori schermo a dimensioni crescenti =="));
    if (QRhi *rhi = gl->getRhi())
        m_lines.append(QStringLiteral("limite di texture della GPU: %1 pixel per lato (backend %2)")
                           .arg(rhi->resourceLimit(QRhi::TextureSizeMax)).arg(rhi->backendName()));
    // Una sola tinta su tutta l'immagine = rendering fallito (e' il sintomo visto su GPU reali).
    auto uniform = [](const QImage &im) {
        const QRgb a = im.pixel(0, 0);
        for (int k = 1; k <= 64; ++k)
            if (im.pixel(im.width() * k / 65, im.height() * (k * 7 % 64 + 1) / 65) != a) return false;
        return true;
    };
    const QList<QSize> sizes = { QSize(3840, 2160), QSize(7680, 4320), QSize(8192, 8192),
                                 QSize(12288, 6912), QSize(16384, 9216), QSize(16384, 16384) };
    const QStringList scenes = { QStringLiteral("records/Static/Hopf Tori.json"),
                                 QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"),
                                 QStringLiteral("surfaces/Implicit/3D/Chmutov.json") };
    for (const QString &scene : scenes) {
        if (!(scene.startsWith(QLatin1String("records/")) ? loadRecord(scene) : loadSurface(scene))) continue;
        gl->stopAllTimers();
        gl->setClocksDrivenByRecorder(true);
        wait(500);
        for (const QSize &sz : sizes) {
            QElapsedTimer t;
            t.start();
            QString renderError;
            const QImage img = ImageCapture::render(gl, sz, double(sz.width()) / sz.height(), &renderError);
            const qint64 ms = t.elapsed();
            const bool ok = !img.isNull() && img.size() == sz;
            const bool flat = ok && uniform(img);
            const QString line = QStringLiteral("%1 %2x%3: %4, %5 ms%6")
                .arg(scene.section(QLatin1Char('/'), -1)).arg(sz.width()).arg(sz.height())
                .arg(ok ? QStringLiteral("OK") : QStringLiteral("NON RIUSCITO")).arg(ms)
                .arg(flat ? QStringLiteral(", IMMAGINE UNIFORME (colore %1)").arg(QColor(img.pixel(0, 0)).name()) : QString());
            m_lines.append(line);
            qInfo().noquote() << "HIRES" << line;
            wait(300);
            if (!ok) break;
        }
        gl->setClocksDrivenByRecorder(false);
    }
}

void ScenarioTest::runImageCaptureScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Immagine a risoluzione libera (ImageCapture) =="));

    // LOGICA PURA.
    check(ImageCapture::sizeFor(16.0 / 9.0, 3840) == QSize(3840, 2160)
              && ImageCapture::sizeFor(2.0 / 3.0, 3000) == QSize(2000, 3000)
              && ImageCapture::sizeFor(1.0, 1000) == QSize(1000, 1000),
          QStringLiteral("sizeFor: 16:9 a 3840 -> 3840x2160, 2:3 a 3000 -> 2000x3000, 1:1 -> quadrato"));
    check(qFuzzyCompare(ImageCapture::verticalScaleFor(2.0, 1.5), 0.75f)
              && qFuzzyCompare(ImageCapture::verticalScaleFor(1.0, 1.5), 1.0f),
          QStringLiteral("verticalScaleFor: piu' largo della vista -> riduce il campo verticale, piu' stretto -> 1"));
    {
        const QRect narrow = ImageCapture::guideRect(QSize(1200, 800), 1.0);     // 1:1 in 3:2
        const QRect wide = ImageCapture::guideRect(QSize(1200, 800), 3.0);       // 3:1 in 3:2
        check(narrow == QRect(200, 0, 800, 800) && wide == QRect(0, 200, 1200, 400),
              QStringLiteral("guideRect: stretto -> piena altezza al centro, largo -> piena larghezza al centro"));
    }
    check(gl->maxTextureSize() >= 4096, QStringLiteral("limite di texture della GPU letto (%1)").arg(gl->maxTextureSize()));
    {
        QImage flat(640, 480, QImage::Format_RGB32);
        flat.fill(Qt::magenta);
        const bool uniform = ImageCapture::isSingleColor(flat);
        flat.setPixel(3, 5, qRgb(0, 0, 0));   // lontano dai punti sparsi, come un filo di wireframe
        check(uniform && !ImageCapture::isSingleColor(flat),
              QStringLiteral("isSingleColor: un pixel diverso, ovunque stia, basta"));
    }
    check(ImageCapture::wireFits(0, 0, 1000000000, 64) && ImageCapture::wireFits(6, 6000000, 1000000000, 1)
              && ImageCapture::wireFits(6, 6000000, 500000, 6) && !ImageCapture::wireFits(6, 6000000, 500000, 7)
              && !ImageCapture::wireFits(32, 80000000, 30000000, 2),
          QStringLiteral("wireFits: desktop senza limiti; a un pixel sempre (la dimensione non crolla); oltre spessore o costo no"));

    if (!loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) return;
    gl->stopAllTimers();
    gl->setClocksDrivenByRecorder(true);
    wait(500);
    check(ImageCapture::secondsPerMegapixel(gl) > 0.0, QStringLiteral("secondi per megapixel misurati"));

    const double viewRatio = double(gl->width()) / double(std::max(1, gl->height()));
    // La frazione di larghezza che il soggetto occupa (pixel diversi dallo sfondo).
    auto spanFraction = [](const QImage &img) {
        const QRgb bg = img.pixel(2, img.height() / 2);
        auto differs = [&](int x, int y) {
            const QRgb p = img.pixel(x, y);
            return std::abs(qRed(p) - qRed(bg)) + std::abs(qGreen(p) - qGreen(bg)) + std::abs(qBlue(p) - qBlue(bg)) > 30;
        };
        int lo = -1, hi = -1;
        const int y = img.height() / 2;
        for (int x = 0; x < img.width(); ++x)
            if (differs(x, y)) { if (lo < 0) lo = x; hi = x; }
        return lo < 0 ? 0.0 : double(hi - lo + 1) / double(img.width());
    };

    QString err;
    const QSize s1 = ImageCapture::sizeFor(viewRatio, 1600);
    const QImage img1 = ImageCapture::render(gl, s1, viewRatio, &err);
    check(!img1.isNull() && img1.size() == s1,
          QStringLiteral("immagine col rapporto della vista: dimensione chiesta (%1x%2) %3")
              .arg(s1.width()).arg(s1.height()).arg(err));

    // Il doppio di larghezza, stessa altezza: con il campo orizzontale della vista il
    // soggetto occupa la stessa frazione di larghezza (col verticale fisso, la meta').
    const double wideRatio = viewRatio * 2.0;
    const QSize s2 = ImageCapture::sizeFor(wideRatio, 3200);
    const QImage img2 = ImageCapture::render(gl, s2, wideRatio, &err);
    check(!img2.isNull() && img2.size() == s2,
          QStringLiteral("immagine larga il doppio: dimensione chiesta (%1x%2) %3")
              .arg(s2.width()).arg(s2.height()).arg(err));
    if (!img1.isNull() && !img2.isNull()) {
        const double f1 = spanFraction(img1), f2 = spanFraction(img2);
        check(f1 > 0.05 && std::abs(f2 - f1) < 0.15 * f1,
              QStringLiteral("immagine piu' larga della vista: il soggetto occupa la stessa frazione di larghezza "
                             "(%1 contro %2; col campo verticale fisso sarebbe la meta')")
                  .arg(f1, 0, 'f', 3).arg(f2, 0, 'f', 3));
    }

    // WIREFRAME: le linee native sono larghe un pixel, in un'immagine grande
    // sparirebbero. Con lo spessore in proporzione l'immagine ha piu' pixel di linea.
    {
        const int prevMode = gl->globalRenderMode();
        gl->setGlobalRenderMode(0);
        check(!gl->hasVisibleWireframe(), QStringLiteral("superficie piena: nessun wireframe visibile (la scelta dello spessore si spegne)"));
        gl->setGlobalRenderMode(2);
        check(gl->hasVisibleWireframe(), QStringLiteral("superficie in wireframe: wireframe visibile (la scelta dello spessore e' attiva)"));
        auto inkOf = [](const QImage &im) {
            const QRgb bg = im.pixel(1, 1);
            qint64 n = 0;
            for (int y = 0; y < im.height(); ++y)
                for (int x = 0; x < im.width(); ++x) {
                    const QRgb p = im.pixel(x, y);
                    if (std::abs(qRed(p) - qRed(bg)) + std::abs(qGreen(p) - qGreen(bg)) + std::abs(qBlue(p) - qBlue(bg)) > 30) ++n;
                }
            return n;
        };
        // Almeno 2.5 volte la vista: lo spessore e' la scala ARROTONDATA, e con
        // una finestra grande (2.x, o la sezione lanciata da sola) 3200 pixel
        // valevano 1.3 volte la vista -> spessore 1, niente strisce, e le tre
        // verifiche qui sotto fallivano per la finestra, non per il codice.
        const int viewLong = int(std::lround(std::max(gl->width(), gl->height()) * gl->devicePixelRatioF()));
        const QSize sw = ImageCapture::sizeFor(viewRatio, std::max(3200, int(2.5 * viewLong)));
        const QImage thick = ImageCapture::render(gl, sw, viewRatio, &err);
        gl->setCaptureLineWidth(1);
        gl->beginHiResCapture(sw.width(), sw.height());
        const QImage thin = gl->getFrameForVideo(sw.width(), sw.height(), true);
        gl->endHiResCapture();
        if (!thick.isNull() && !thin.isNull()) {
            const qint64 a1 = inkOf(thin), a2 = inkOf(thick);
            check(gl->wireframeQuadsActive() && gl->wireframeQuadsEligible(),
                  QStringLiteral("wireframe parametrico: nella cattura si disegna a strisce di triangoli"));
            check(a2 > a1 * 1.5, QStringLiteral("wireframe in un'immagine grande: pixel di linea %1 con spessore, %2 senza").arg(a2).arg(a1));
            thick.save(m_outDir + QStringLiteral("/image-capture-wire-thick.png"));
            thin.save(m_outDir + QStringLiteral("/image-capture-wire-thin.png"));
            // Un fotogramma fallito (tutto di un colore) col wireframe: si riprova con
            // meno spessore; se falliscono tutti, un errore e non un'immagine "salvata".
            ImageCapture::setTestBlankFrames(1);
            const QImage retried = ImageCapture::render(gl, sw, viewRatio, &err);
            check(!retried.isNull() && !ImageCapture::isSingleColor(retried),
                  QStringLiteral("wireframe, fotogramma fallito: si riprova e l'immagine esce"));
            ImageCapture::setTestBlankFrames(100);
            err.clear();
            const QImage allFailed = ImageCapture::render(gl, sw, viewRatio, &err);
            ImageCapture::setTestBlankFrames(0);
            check(allFailed.isNull() && !err.isEmpty(),
                  QStringLiteral("wireframe, tutti i fotogrammi falliti: nessuna immagine, errore (%1)").arg(err));
            check(!gl->m_wireQuadVbo, QStringLiteral("a cattura finita il buffer delle strisce e' liberato"));
        } else {
            check(false, QStringLiteral("wireframe: immagine vuota"));
        }
        gl->setGlobalRenderMode(prevMode);
    }
    // Senza wireframe ridurre lo spessore non serve: un tentativo solo. Una scena
    // davvero uniforme (il solo sfondo) non e' un fallimento.
    {
        ImageCapture::setTestBlankFrames(1);
        err.clear();
        const QImage failed = ImageCapture::render(gl, s1, viewRatio, &err);
        ImageCapture::setTestBlankFrames(0);
        check(failed.isNull() && !err.isEmpty(), QStringLiteral("superficie piena, fotogramma fallito: errore al primo tentativo"));
        const float prevAlpha = gl->globalAlpha();
        gl->setAlpha(0.0f);
        wait(200);
        const QImage background = ImageCapture::render(gl, s1, viewRatio, &err);
        gl->setAlpha(prevAlpha);
        wait(200);
        check(!background.isNull() && ImageCapture::isSingleColor(background),
              QStringLiteral("scena di solo sfondo: l'immagine uniforme si salva"));
    }

    // Piu' stretta della vista: il campo verticale non cambia, si taglia ai lati.
    const double narrowRatio = viewRatio * 0.5;
    const QSize s3 = ImageCapture::sizeFor(narrowRatio, 1600);
    const QImage img3 = ImageCapture::render(gl, s3, narrowRatio, &err);
    check(!img3.isNull() && img3.size() == s3,
          QStringLiteral("immagine piu' stretta: dimensione chiesta (%1x%2)").arg(s3.width()).arg(s3.height()));
    // Dopo lo scatto il campo visivo e' quello di prima (stessa immagine di prima).
    const QImage again = ImageCapture::render(gl, s1, viewRatio, &err);
    check(!again.isNull() && again == img1, QStringLiteral("dopo uno scatto largo, il campo visivo e' tornato quello della vista"));
    {
        auto inkOf = [](const QImage &im) {
            const QRgb bg = im.pixel(1, 1);
            qint64 n = 0;
            for (int y = 0; y < im.height(); ++y)
                for (int x = 0; x < im.width(); ++x) {
                    const QRgb p = im.pixel(x, y);
                    if (std::abs(qRed(p) - qRed(bg)) + std::abs(qGreen(p) - qGreen(bg)) + std::abs(qBlue(p) - qBlue(bg)) > 30) ++n;
                }
            return n;
        };
        // Scena fitta in wireframe a una dimensione grande: troppi ridisegni per lo
        // spessore facevano fallire la GPU (immagine tutta magenta).
        if (loadRecord(QStringLiteral("records/Static/Hopf Tori.json"))) {
            gl->stopAllTimers();
            gl->setClocksDrivenByRecorder(true);
            wait(400);
            const QSize sb = ImageCapture::sizeFor(viewRatio, 7680);
            const QImage dense = ImageCapture::render(gl, sb, viewRatio, &err);
            check(!dense.isNull() && inkOf(dense) > 5000,
                  QStringLiteral("wireframe fitto a 7680 px: l'immagine non e' di un solo colore (%1 pixel di linea)")
                      .arg(dense.isNull() ? 0 : inkOf(dense)));
            gl->setClocksDrivenByRecorder(false);
        }
    }
    // WIREFRAME A STRISCE contro linee native: il taglio CUTOUT e le giunzioni.
    {
        auto wireShot = [&](int width, const QSize &size) {
            gl->setCaptureLineWidth(width);
            gl->beginHiResCapture(size.width(), size.height());
            const QImage im = gl->getFrameForVideo(size.width(), size.height(), true);
            gl->setCaptureLineWidth(1);
            gl->endHiResCapture();
            return im.convertToFormat(QImage::Format_RGB32);
        };
        auto inked = [](const QImage &im, int x, int y) {
            const QRgb bg = im.pixel(1, 1), p = im.pixel(x, y);
            return std::abs(qRed(p) - qRed(bg)) + std::abs(qGreen(p) - qGreen(bg)) + std::abs(qBlue(p) - qBlue(bg)) > 30;
        };
        const QSize sw = ImageCapture::sizeFor(viewRatio, 3200);
        // Il taglio dipende da (u,v): le strisce tagliano dove tagliano le linee native, ne'
        // piu' ne' meno (con (u,v) sbagliati sparivano bande intere). Ogni pixel di una delle
        // due immagini ha una linea dell'altra a pochi pixel.
        // Come uncovered, a una dimensione qualunque.
        auto uncoveredIn = [&](const QImage &a, const QImage &b, const QSize &sz) {
            QVector<char> ink(sz.width() * sz.height(), 0);
            for (int y = 0; y < sz.height(); ++y)
                for (int x = 0; x < sz.width(); ++x)
                    ink[y * sz.width() + x] = inked(b, x, y);
            QPair<qint64, qint64> n(0, 0);
            for (int y = 3; y + 3 < sz.height(); ++y)
                for (int x = 3; x + 3 < sz.width(); ++x) {
                    if (!inked(a, x, y)) continue;
                    ++n.first;
                    bool hasInkNearby = false;
                    for (int dy = -3; dy <= 3 && !hasInkNearby; ++dy)
                        for (int dx = -3; dx <= 3 && !hasInkNearby; ++dx)
                            hasInkNearby = ink[(y + dy) * sz.width() + x + dx];
                    if (!hasInkNearby) ++n.second;
                }
            return n;
        };
        // Pixel di linea di a e quanti di loro non hanno una linea di b entro 3 pixel.
        auto uncovered = [&](const QImage &a, const QImage &b) {
            QVector<char> ink(sw.width() * sw.height(), 0);
            for (int y = 0; y < sw.height(); ++y)
                for (int x = 0; x < sw.width(); ++x)
                    ink[y * sw.width() + x] = inked(b, x, y);
            QPair<qint64, qint64> n(0, 0);
            for (int y = 3; y + 3 < sw.height(); ++y)
                for (int x = 3; x + 3 < sw.width(); ++x) {
                    if (!inked(a, x, y)) continue;
                    ++n.first;
                    bool hasInkNearby = false;
                    for (int dy = -3; dy <= 3 && !hasInkNearby; ++dy)
                        for (int dx = -3; dx <= 3 && !hasInkNearby; ++dx)
                            hasInkNearby = ink[(y + dy) * sw.width() + x + dx];
                    if (!hasInkNearby) ++n.second;
                }
            return n;
        };
        if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Multi Meshes/Octahedron Bands.json"))) {
            gl->stopAllTimers();
            gl->setClocksDrivenByRecorder(true);
            gl->setGlobalRenderMode(2);
            wait(500);
            const QImage native = wireShot(1, sw), strips = wireShot(3, sw);
            const bool quads = gl->wireframeQuadsActive() && gl->wireframeQuadsEligible();
            strips.save(m_outDir + QStringLiteral("/image-capture-cutout-strips.png"));
            const QPair<qint64, qint64> extra = uncovered(strips, native), missing = uncovered(native, strips);
            check(quads && extra.first > 1000 && extra.second < extra.first / 200 && missing.second < missing.first / 200,
                  QStringLiteral("wireframe con taglio CUTOUT: strisce (%1) e linee native coincidono "
                                 "(%2 pixel di striscia di troppo, %3 di linea mancanti su %4)")
                      .arg(quads).arg(extra.second).arg(missing.second).arg(missing.first));
            gl->setClocksDrivenByRecorder(false);
        }
        // LA CAMERA SULLA SUPERFICIE: i segmenti con un estremo dietro la
        // camera. Le linee native li tagliano al piano vicino; le strisce li
        // buttavano interi, e nelle immagini scattate da dentro la superficie
        // mancavano proprio le linee piu' vicine. Mobius Racing corre a 0.05
        // sopra il nastro; a maglie larghe (20 passi) i segmenti che passano
        // sotto la camera arrivano dentro la vista. La camera si porta a tempi
        // fissi del path (applyCameraAt): gli scatti sono gli stessi a ogni giro.
        if (loadRecord(QStringLiteral("records/Paths/Parametric/Surfaces/Equations/Non-orientables/Mobius Racing.json"))) {
            Ui::MainWindow *ui = m_mw->ui;
            gl->stopAllTimers();
            gl->setClocksDrivenByRecorder(true);
            ui->lineSteps->setText(QStringLiteral("20"));
            emit ui->lineSteps->editingFinished();
            wait(900);
            gl->setGlobalRenderMode(2);
            wait(400);
            const QSize sc = ImageCapture::sizeFor(viewRatio, 1200);
            qint64 worstMissing = 0, worstTotal = 0;
            int worstAt = 0;
            bool quads = true;
            QImage worstStrips, worstNative;
            QStringList trace;
            // Il passaggio graduale alla vista del path (advancePathHandoff,
            // 40 passi) dipende da quanti tick sono corsi prima dello stop:
            // lo si completa, cosi' la camera e' quella del path e basta.
            for (int i = 0; i < 45; ++i) m_mw->m_paths->applyCameraAt(CameraPaths::Path3D, 0.0f);
            for (int k = 0; k < 36; ++k) {
                m_mw->m_paths->applyCameraAt(CameraPaths::Path3D, 0.35f * float(k));
                wait(60);
                const QImage native = wireShot(1, sc), strips = wireShot(3, sc);
                quads = quads && gl->wireframeQuadsActive() && gl->wireframeQuadsEligible();
                const QPair<qint64, qint64> m = uncoveredIn(native, strips, sc);
                trace << QStringLiteral("%1/%2").arg(m.second).arg(m.first);
                if (m.second > worstMissing || (m.second == worstMissing && m.first > worstTotal)) {
                    worstMissing = m.second; worstTotal = m.first; worstAt = k;
                    worstStrips = strips; worstNative = native;
                }
            }
            worstStrips.save(m_outDir + QStringLiteral("/image-capture-racing-strips.png"));
            worstNative.save(m_outDir + QStringLiteral("/image-capture-racing-native.png"));
            check(quads && worstTotal > 1000 && worstMissing <= 20,
                  QStringLiteral("wireframe con la camera sulla superficie (Mobius Racing, 20 passi): le strisce hanno anche "
                                 "le linee che vanno dietro la camera (peggior scatto %1: %2 di linea mancanti su %3) [%4]")
                      .arg(worstAt).arg(worstMissing).arg(worstTotal).arg(trace.join(QLatin1Char(' '))));
            gl->setClocksDrivenByRecorder(false);
        }
        // Alpha < 1 in WIREFRAME: le linee escono OPACHE. Il wireframe non ha
        // trasparenza (GLWidget forza alpha 1 sui blocchi disegnati in
        // wireframe, vedi "WIREFRAME OPACO"; prima un alpha dato in solido
        // rendeva le linee sbiadite o invisibili). Qui si verificava che una
        // linea SEMITRASPARENTE si miscelasse una volta sola dove i segmenti si
        // toccano: con le linee opache la domanda non si pone piu', e il test
        // controlla invece che alpha 0.5 non le sbiadisca.
        if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) {
            gl->stopAllTimers();
            gl->setClocksDrivenByRecorder(true);
            gl->setColor(1.0f, 1.0f, 1.0f);
            gl->setAlpha(0.5f);
            gl->setGlobalRenderMode(2);
            wait(500);
            const QImage im = wireShot(6, sw);
            im.save(m_outDir + QStringLiteral("/image-capture-wire-alpha.png"));
            const int bg = qRed(im.pixel(1, 1));
            const int full = bg + (255 - bg) * 9 / 10;
            qint64 line = 0, opaque = 0;
            for (int y = 0; y < im.height(); ++y)
                for (int x = 0; x < im.width(); ++x) {
                    const int r = qRed(im.pixel(x, y));
                    if (r > bg + 20) ++line;
                    if (r >= full) ++opaque;
                }
            check(line > 1000 && opaque > line * 6 / 10,
                  QStringLiteral("wireframe con alpha 0.5: linee opache, %1 pixel pieni su %2 di linea (%3%)")
                      .arg(opaque).arg(line).arg(100.0 * double(opaque) / double(std::max<qint64>(1, line)), 0, 'f', 1));
            gl->setClocksDrivenByRecorder(false);
        }
        if (!loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) return;
        gl->stopAllTimers();
        gl->setClocksDrivenByRecorder(true);
        wait(300);
    }
    // IL FLUSSO INTERO, col dialogo vero: lo si accetta da un timer dopo averne
    // fatto uno screenshot, il file va in un percorso di prova.
    {
        const QString out = m_outDir + QStringLiteral("/image-capture-flow.png");
        QFile::remove(out);
        ImageCapture::setTestSavePath(out);
        QString dialogPng = m_outDir + QStringLiteral("/image-capture-dialog.png");
        // Le chiavi che il dialogo ricorda: il test non deve dipendere da cio' che
        // una prova a mano ha salvato.
        auto clearImageSettings = [] {
            QSettings st;
            for (const char *k : { "imagePrintLength", "imagePrintUnit", "imageDpi", "imageSizeMode", "imageLongSide",
                                   "imageRatioIndex", "imageExactW", "imageExactH" })
                st.remove(QString::fromLatin1(k));
        };
        clearImageSettings();
        // Il menu "Size by": lato lungo, stampa (non su telefono), larghezza x altezza.
        auto setSizeMode = [](QDialog *d, const QString &item) {
            for (QComboBox *c : d->findChildren<QComboBox *>())
                if (c->findText(QStringLiteral("Print size")) >= 0 || c->findText(QStringLiteral("Width × height (px)")) >= 0)
                    c->setCurrentIndex(std::max(0, c->findText(item)));
        };
        bool sawDialog = false;
        QString printText;
        ImageCapture::setTestDialogHandler([&](QDialog *d) {
            sawDialog = true;
            d->grab().save(dialogPng);
            // La misura di stampa (desktop e iPad): 50 cm a 300 dpi sono 5906 pixel.
            setSizeMode(d, QStringLiteral("Print size"));
            QCoreApplication::processEvents();
            d->grab().save(m_outDir + QStringLiteral("/image-capture-dialog-print.png"));
            for (QLabel *l : d->findChildren<QLabel *>())
                if (l->text().contains(QStringLiteral("megapixel"))) printText = l->text();
            // Si torna ai pixel per lo scatto vero.
            setSizeMode(d, QStringLiteral("Long side (px)"));
            d->accept();
        });
        const bool done = ImageCapture::run(gl, m_mw, m_outDir);
        ImageCapture::setTestSavePath(QString());
        ImageCapture::setTestDialogHandler(nullptr);
        const QSize onDisk = QImageReader(out).size();
        check(printText.contains(QStringLiteral("5906")),
              QStringLiteral("misura di stampa: 50 cm a 300 dpi -> 5906 pixel (%1)")
                  .arg(QString(printText).remove(QRegularExpression(QStringLiteral("<[^>]*>"))).left(60)));
        check(sawDialog && done && QFile::exists(out) && onDisk.isValid() && onDisk.width() > 100,
              QStringLiteral("flusso intero: dialogo, rendering e PNG salvato (dialogo %1, salvato %2, su disco %3x%4)")
                  .arg(sawDialog).arg(done).arg(onDisk.width()).arg(onDisk.height()));
        // SUL TELEFONO il dialogo sta nell'angolo in alto a sinistra della
        // finestra (dentro l'area sicura): centrato copriva buona parte della
        // vista e il riquadro guida non si vedeva. Qui il ramo del telefono
        // forzato (setTestCornerDialog), poi Cancel.
        {
            QPoint at(-1, -1);
            ImageCapture::setTestCornerDialog(true);
            ImageCapture::setTestDialogHandler([&](QDialog *d) {
                QCoreApplication::processEvents();
                at = d->pos();
                d->reject();
            });
            ImageCapture::run(gl, m_mw, m_outDir);
            ImageCapture::setTestCornerDialog(false);
            ImageCapture::setTestDialogHandler(nullptr);
            QMargins safe;
            if (QWindow *w = m_mw->windowHandle()) safe = w->safeAreaMargins();
            const QPoint expected = m_mw->geometry().topLeft() + QPoint(safe.left() + 8, safe.top() + 8);
            check((at - expected).manhattanLength() <= 4,
                  QStringLiteral("telefono: il dialogo sta nell'angolo in alto a sinistra della finestra (a %1,%2, atteso %3,%4)")
                      .arg(at.x()).arg(at.y()).arg(expected.x()).arg(expected.y()));
        }
        // IL TESTO SI LEGGE TUTTO, in ogni modo e con le righe che le scelte
        // aggiungono (rapporto, trascinamento): il dialogo cresce col testo.
        // Prima restava alto come all'apertura e l'ultima riga usciva tagliata.
        // Anche col ramo del telefono, dove il dialogo e' ancorato all'angolo.
        for (const bool corner : { false, true }) {
            QStringList report;
            bool allFit = true;
            ImageCapture::setTestCornerDialog(corner);
            ImageCapture::setTestDialogHandler([&](QDialog *d) {
                QLabel *info = d->findChild<QLabel *>(QStringLiteral("imageInfo"));
                // 1:1, piu' stretto della vista: compare la riga del trascinamento.
                for (QComboBox *c : d->findChildren<QComboBox *>())
                    if (c->findText(QStringLiteral("1:1")) >= 0) { c->setCurrentIndex(c->findText(QStringLiteral("1:1"))); break; }
                if (auto *w = d->findChild<QSpinBox *>(QStringLiteral("imageExactW"))) w->setValue(1203);
                if (auto *h = d->findChild<QSpinBox *>(QStringLiteral("imageExactH"))) h->setValue(1301);
                for (const QString &mode : { QStringLiteral("Width × height (px)"), QStringLiteral("Long side (px)"),
                                             QStringLiteral("Print size"), QStringLiteral("Width × height (px)") }) {
                    setSizeMode(d, mode);
                    QCoreApplication::processEvents();
                    QCoreApplication::processEvents();
                    const int need = info ? info->heightForWidth(info->width()) : -1;
                    const bool fits = info && need > 0 && info->height() >= need
                                      && info->geometry().bottom() < d->height();
                    allFit = allFit && fits;
                    report << QStringLiteral("%1 %2/%3").arg(mode.section(QLatin1Char(' '), 0, 0))
                                  .arg(info ? info->height() : -1).arg(need);
                }
                d->reject();
            });
            ImageCapture::run(gl, m_mw, m_outDir);
            ImageCapture::setTestCornerDialog(false);
            ImageCapture::setTestDialogHandler(nullptr);
            check(allFit, QStringLiteral("dialogo%1: il testo informativo si legge tutto in ogni modo (altezza/necessaria: %2)")
                              .arg(corner ? QStringLiteral(" nell'angolo (telefono)") : QString(),
                                   report.join(QStringLiteral(", "))));
        }
        // IL DITO: il riquadro si trascina coi tocchi, e il DOPPIO TOCCO lo
        // ricentra come il doppio clic. Accettando i tocchi Qt non sintetizza
        // il doppio clic: prima sul telefono il doppio tocco non faceva nulla.
        // Due tocchi piu' distanti dell'intervallo del doppio clic no.
        {
            double afterDrag = 0.0, afterDoubleTap = 1.0, afterSlowTaps = 0.0;
            ImageCapture::setTestDialogHandler([&](QDialog *d) {
                for (QComboBox *c : d->findChildren<QComboBox *>())
                    if (c->findText(QStringLiteral("1:1")) >= 0) { c->setCurrentIndex(c->findText(QStringLiteral("1:1"))); break; }
                setSizeMode(d, QStringLiteral("Long side (px)"));
                QCoreApplication::processEvents();
                QWidget *guide = gl->findChild<QWidget *>(QStringLiteral("imageFrameGuide"));
                if (!guide) { d->reject(); return; }
                const auto touchAt = [&](QEvent::Type type, QEventPoint::State state, const QPointF &at) {
                    // La posizione locale (position()) il costruttore non la
                    // scrive: senza, il riquadro riceveva sempre (0, 0).
                    QEventPoint pt(1, state, at, guide->mapToGlobal(at));
                    QMutableEventPoint::setPosition(pt, at);
                    QTouchEvent te(type, nullptr, Qt::NoModifier, { pt });
                    QCoreApplication::sendEvent(guide, &te);
                };
                const auto tap = [&](const QPointF &at) {
                    touchAt(QEvent::TouchBegin, QEventPoint::Pressed, at);
                    touchAt(QEvent::TouchEnd, QEventPoint::Released, at);
                };
                const auto position = [&] { return guide->property("framePosition").toPointF().x(); };
                const QPointF c(guide->width() / 2.0, guide->height() / 2.0);
                const QPointF right = c + QPointF(guide->width() / 8.0, 0.0);
                // Trascinamento col dito.
                touchAt(QEvent::TouchBegin, QEventPoint::Pressed, c);
                touchAt(QEvent::TouchUpdate, QEventPoint::Updated, right);
                touchAt(QEvent::TouchEnd, QEventPoint::Released, right);
                afterDrag = position();
                // Doppio tocco: al centro.
                tap(right);
                tap(right + QPointF(2.0, 1.0));
                afterDoubleTap = position();
                // Di nuovo a destra, poi due tocchi lenti: resta dov'e'.
                touchAt(QEvent::TouchBegin, QEventPoint::Pressed, c);
                touchAt(QEvent::TouchUpdate, QEventPoint::Updated, right);
                touchAt(QEvent::TouchEnd, QEventPoint::Released, right);
                tap(right);
                wait(QGuiApplication::styleHints()->mouseDoubleClickInterval() + 150);
                tap(right);
                afterSlowTaps = position();
                d->reject();
            });
            ImageCapture::run(gl, m_mw, m_outDir);
            ImageCapture::setTestDialogHandler(nullptr);
            check(afterDrag > 0.1 && std::abs(afterDoubleTap) < 1e-9 && afterSlowTaps > 0.1,
                  QStringLiteral("dito: il riquadro si trascina (%1), il doppio tocco lo ricentra (%2), due tocchi lenti no (%3)")
                      .arg(afterDrag, 0, 'f', 2).arg(afterDoubleTap, 0, 'f', 2).arg(afterSlowTaps, 0, 'f', 2));
        }
        // IL DIALOGO RESTA DAVANTI. Sul Mac un clic nella finestra principale
        // la porta sopra il dialogo; dal secondo clic (il doppio clic che
        // ricentra il riquadro) non arrivava piu' un WindowActivate e il dialogo
        // restava coperto, con la finestra principale bloccata dalla sessione
        // (non si chiudeva nemmeno col Quit). Qui il riordino del sistema si
        // rifa' con raise() sulla finestra principale, poi un doppio clic sul
        // riquadro: il dialogo deve tornare davanti (topLevelAt legge l'ordine
        // vero delle finestre).
        {
            bool coveredFirst = false, frontAfter = false, recentred = false, appActive = true;
            ImageCapture::setTestDialogHandler([&](QDialog *d) {
                for (QComboBox *c : d->findChildren<QComboBox *>())
                    if (c->findText(QStringLiteral("1:1")) >= 0) { c->setCurrentIndex(c->findText(QStringLiteral("1:1"))); break; }
                setSizeMode(d, QStringLiteral("Long side (px)"));
                wait(300);
                QWidget *guide = gl->findChild<QWidget *>(QStringLiteral("imageFrameGuide"));
                const QPoint probe = d->frameGeometry().center();
                m_mw->raise();
                wait(300);
                // Sul Mac la finestra strumento si nasconde quando l'app non e'
                // in primo piano (l'utente lavora in un'altra finestra): li' il
                // controllo non dice nulla.
                appActive = QGuiApplication::applicationState() == Qt::ApplicationActive;
                coveredFirst = QGuiApplication::topLevelAt(probe) != d->windowHandle();
                if (guide) {
                    const QPointF at(guide->width() * 0.6, guide->height() / 2.0);
                    // Prima a destra col trascinamento, poi il doppio clic.
                    guide->setProperty("framePosition", QPointF());
                    const QPointF g = guide->mapToGlobal(at);
                    for (const auto &[type, buttons] : std::initializer_list<std::pair<QEvent::Type, Qt::MouseButtons>>{
                             { QEvent::MouseButtonPress, Qt::LeftButton }, { QEvent::MouseButtonRelease, Qt::NoButton },
                             { QEvent::MouseButtonDblClick, Qt::LeftButton }, { QEvent::MouseButtonRelease, Qt::NoButton } }) {
                        QMouseEvent me(type, at, g, Qt::LeftButton, buttons, Qt::NoModifier);
                        QCoreApplication::sendEvent(guide, &me);
                    }
                    recentred = guide->property("framePosition").toPointF().isNull();
                }
                wait(300);
                frontAfter = QGuiApplication::topLevelAt(probe) == d->windowHandle();
                d->reject();
            });
            ImageCapture::run(gl, m_mw, m_outDir);
            ImageCapture::setTestDialogHandler(nullptr);
            // Sul Mac il dialogo e' una finestra strumento: la finestra
            // principale non lo copre nemmeno portata davanti. Altrove lo copre,
            // e il doppio clic deve riportarlo su.
#ifdef Q_OS_MACOS
            const bool coveredOk = !coveredFirst;
#else
            const bool coveredOk = coveredFirst;
#endif
            check((!appActive || (coveredOk && frontAfter)) && recentred,
                  QStringLiteral("doppio clic sul riquadro con la finestra principale davanti: il dialogo e' davanti "
                                 "(coperto prima %1, davanti dopo %2, riquadro al centro %3)%4")
                      .arg(coveredFirst).arg(frontAfter).arg(recentred)
                      .arg(appActive ? QString() : QStringLiteral(" [app non in primo piano: ordine delle finestre non verificato]")));
        }
        // CANCEL DOPO UN DOPPIO CLIC SUL RIQUADRO, con eventi del sistema a
        // finestre (QWindowSystemInterface: la stessa strada dei clic veri,
        // doppio clic sintetizzato da Qt): il dialogo si chiude, run() torna,
        // la cornice sparisce e la finestra principale e' di nuovo libera.
        {
            bool dialogClosed = false;
            // L'IMMAGINE DELLA FINESTRA (backing store): li' il riquadro dipinge
            // la velatura, sopra la vista che ha un disegno suo. Alfa medio sulla
            // striscia di sinistra della vista, fuori dal riquadro 1:1.
            const auto stripAlpha = [&]() {
                QBackingStore *bs = m_mw->window()->backingStore();
                const QImage *img = bs ? dynamic_cast<const QImage *>(bs->paintDevice()) : nullptr;
                if (!img || img->isNull()) return -1.0;
                const qreal dpr = img->devicePixelRatio();
                const QPoint tl = gl->mapTo(m_mw->window(), QPoint(0, 0));
                const QRect r(QPoint(int(tl.x() * dpr), int(tl.y() * dpr)),
                              QSize(int(gl->width() / 8 * dpr), int(gl->height() * dpr)));
                double sum = 0.0; int n = 0;
                for (int y = r.top(); y <= r.bottom() && y < img->height(); y += 4)
                    for (int x = r.left(); x <= r.right() && x < img->width(); x += 4) { sum += qAlpha(img->pixel(x, y)); ++n; }
                return n ? sum / n : -1.0;
            };
            double alphaDuring = -1.0;
            ImageCapture::setTestDialogHandler([&](QDialog *d) {
                for (QComboBox *c : d->findChildren<QComboBox *>())
                    if (c->findText(QStringLiteral("1:1")) >= 0) { c->setCurrentIndex(c->findText(QStringLiteral("1:1"))); break; }
                setSizeMode(d, QStringLiteral("Long side (px)"));
                wait(300);
                QWidget *guide = gl->findChild<QWidget *>(QStringLiteral("imageFrameGuide"));
                QWindow *mainWin = m_mw->window()->windowHandle();
                // Un trascinamento vero del riquadro (il residuo compariva solo dopo).
                if (guide && mainWin) {
                    const QPointF from(guide->mapTo(m_mw->window(), QPoint(guide->width() / 2, guide->height() / 2)));
                    const QPointF to = from + QPointF(guide->width() / 10.0, 0.0);
                    using WSI = QWindowSystemInterface;
                    WSI::handleMouseEvent<WSI::SynchronousDelivery>(mainWin, from, mainWin->mapToGlobal(from), Qt::LeftButton, Qt::LeftButton, QEvent::MouseButtonPress);
                    for (int k = 1; k <= 5; ++k) {
                        const QPointF at = from + (to - from) * (k / 5.0);
                        WSI::handleMouseEvent<WSI::SynchronousDelivery>(mainWin, at, mainWin->mapToGlobal(at), Qt::LeftButton, Qt::NoButton, QEvent::MouseMove);
                        wait(30);
                    }
                    WSI::handleMouseEvent<WSI::SynchronousDelivery>(mainWin, to, mainWin->mapToGlobal(to), Qt::NoButton, Qt::LeftButton, QEvent::MouseButtonRelease);
                    wait(300);
                }
                alphaDuring = stripAlpha();
                const auto click = [](QWindow *w, const QPointF &local, int times) {
                    const QPointF global = w->mapToGlobal(local);
                    for (int i = 0; i < times; ++i) {
                        QWindowSystemInterface::handleMouseEvent<QWindowSystemInterface::SynchronousDelivery>(
                            w, local, global, Qt::LeftButton, Qt::LeftButton, QEvent::MouseButtonPress);
                        QWindowSystemInterface::handleMouseEvent<QWindowSystemInterface::SynchronousDelivery>(
                            w, local, global, Qt::NoButton, Qt::LeftButton, QEvent::MouseButtonRelease);
                    }
                };
                if (guide && mainWin)
                    click(mainWin, QPointF(guide->mapTo(m_mw->window(), QPoint(int(guide->width() * 0.6), guide->height() / 2))), 2);
                wait(400);
                QPushButton *cancel = nullptr;
                for (QPushButton *b : d->findChildren<QPushButton *>())
                    if (b->text() == QLatin1String("Cancel")) cancel = b;
                if (cancel && d->windowHandle())
                    click(d->windowHandle(), QPointF(cancel->mapTo(d, cancel->rect().center())), 1);
                wait(400);
                dialogClosed = !d->isVisible();
                if (d->isVisible()) d->reject();   // non resti aperto se il clic non e' arrivato
            });
            const bool done = ImageCapture::run(gl, m_mw, m_outDir);
            ImageCapture::setTestDialogHandler(nullptr);
            wait(300);
            const bool guideGone = gl->findChild<QWidget *>(QStringLiteral("imageFrameGuide")) == nullptr;
            const double alphaAfter = stripAlpha();
            // La velatura c'era (alfa alto) e dopo il Cancel non deve restare.
            const bool veilGone = alphaDuring > 40.0 && alphaAfter >= 0.0 && alphaAfter < 10.0;
            check(dialogClosed && !done && guideGone && veilGone,
                  QStringLiteral("trascinamento, doppio clic sul riquadro e Cancel col mouse: dialogo chiuso %1, cornice sparita %2, "
                                 "velatura ripulita dall'immagine della finestra %3 (alfa durante %4, dopo %5)")
                      .arg(dialogClosed).arg(guideGone).arg(veilGone)
                      .arg(alphaDuring, 0, 'f', 1).arg(alphaAfter, 0, 'f', 1));
        }
        // DOPO IL DIALOGO, con Capture e con Cancel: la sessione non resta
        // addosso all'app. Le voci della barra dei menu tornano come prima
        // (la sessione le spegne) e la finestra principale riceve di nuovo i
        // clic (la sessione li tiene per il riquadro): un clic vero sulla vista
        // (QWindowSystemInterface) deve arrivarle.
        {
            QMenuBar *bar = m_mw->findChild<QMenuBar *>();
            auto menuStates = [&]() {
                QList<bool> states;
                std::function<void(const QList<QAction *> &)> walk = [&](const QList<QAction *> &acts) {
                    for (QAction *a : acts) {
                        if (!a || a->isSeparator()) continue;
                        states << a->isEnabled();
                        if (a->menu()) walk(a->menu()->actions());
                    }
                };
                if (bar) walk(bar->actions());
                return states;
            };
            struct PressCounter : QObject {
                int presses = 0;
                bool eventFilter(QObject *, QEvent *e) override {
                    // Anche il doppio clic: due giri ravvicinati nello stesso
                    // punto (Cancel e' rapido) Qt li consegna cosi'.
                    if (e->type() == QEvent::MouseButtonPress || e->type() == QEvent::MouseButtonDblClick) ++presses;
                    return false;
                }
            };
            const QString out = m_outDir + QStringLiteral("/image-capture-after.png");
            for (const bool capture : { true, false }) {
                const QList<bool> before = menuStates();
                bool menusOffDuring = true;
                ImageCapture::setTestSavePath(out);
                ImageCapture::setTestDialogHandler([&](QDialog *d) {
                    for (QAction *a : bar ? bar->actions() : QList<QAction *>())
                        if (a && !a->isSeparator() && a->isEnabled()) menusOffDuring = false;
                    setSizeMode(d, QStringLiteral("Long side (px)"));
                    for (QSpinBox *sb : d->findChildren<QSpinBox *>())
                        if (sb->maximum() > 2000 && sb->singleStep() == 256) sb->setValue(800);
                    QCoreApplication::processEvents();
                    if (capture) d->accept(); else d->reject();
                });
                const bool done = ImageCapture::run(gl, m_mw, m_outDir);
                ImageCapture::setTestDialogHandler(nullptr);
                ImageCapture::setTestSavePath(QString());
                wait(300);
                const QList<bool> after = menuStates();
                PressCounter counter;
                gl->installEventFilter(&counter);
                if (QWindow *win = m_mw->window()->windowHandle()) {
                    const QPointF at(gl->mapTo(m_mw->window(), QPoint(gl->width() / 2, gl->height() / 2)));
                    using WSI = QWindowSystemInterface;
                    WSI::handleMouseEvent<WSI::SynchronousDelivery>(win, at, win->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, QEvent::MouseButtonPress);
                    WSI::handleMouseEvent<WSI::SynchronousDelivery>(win, at, win->mapToGlobal(at), Qt::NoButton, Qt::LeftButton, QEvent::MouseButtonRelease);
                }
                wait(100);
                gl->removeEventFilter(&counter);
                check(done == capture && menusOffDuring && !before.isEmpty() && after == before && counter.presses > 0,
                      QStringLiteral("dopo %1: menu spenti durante %2, poi come prima %3 (%4 voci); la vista riceve di nuovo i clic %5")
                          .arg(capture ? QStringLiteral("Capture") : QStringLiteral("Cancel"))
                          .arg(menusOffDuring).arg(after == before).arg(before.size()).arg(counter.presses > 0));
            }
            QFile::remove(out);
        }
        clearImageSettings();
        // A misura di stampa i dpi vanno nel file: 10 cm a 300 dpi.
        const QString outPrint = m_outDir + QStringLiteral("/image-capture-print.png");
        ImageCapture::setTestSavePath(outPrint);
        ImageCapture::setTestDialogHandler([&](QDialog *d) {
            setSizeMode(d, QStringLiteral("Print size"));
            for (QDoubleSpinBox *s : d->findChildren<QDoubleSpinBox *>()) s->setValue(10.0);
            QCoreApplication::processEvents();
            d->accept();
        });
        const bool donePrint = ImageCapture::run(gl, m_mw, m_outDir);
        ImageCapture::setTestSavePath(QString());
        ImageCapture::setTestDialogHandler(nullptr);
        const QImage printed(outPrint);
        check(donePrint && std::abs(printed.dotsPerMeterX() - 11811) <= 1 && std::abs(printed.dotsPerMeterY() - 11811) <= 1
                  && printed.width() == 1181,
              QStringLiteral("misura di stampa nel PNG: %1 punti al metro (300 dpi), %2 pixel di lato")
                  .arg(printed.dotsPerMeterX()).arg(printed.width()));
        // LARGHEZZA E ALTEZZA scritte una per una: lati senza fattori comuni (come
        // i 5461 x 5734 chiesti dall'utente, che nessun rapporto Custom fino a 999
        // esprime), e il PNG deve uscire esattamente di quei pixel. Piccoli, per
        // la velocita' del test.
        const QString outExact = m_outDir + QStringLiteral("/image-capture-exact.png");
        QFile::remove(outExact);
        ImageCapture::setTestSavePath(outExact);
        bool ratioHidden = false;
        ImageCapture::setTestDialogHandler([&](QDialog *d) {
            setSizeMode(d, QStringLiteral("Width × height (px)"));
            if (auto *w = d->findChild<QSpinBox *>(QStringLiteral("imageExactW"))) w->setValue(1203);
            if (auto *h = d->findChild<QSpinBox *>(QStringLiteral("imageExactH"))) h->setValue(1301);
            QCoreApplication::processEvents();
            for (QComboBox *c : d->findChildren<QComboBox *>())
                if (c->findText(QStringLiteral("16:9")) >= 0) ratioHidden = !c->isVisible();
            d->grab().save(m_outDir + QStringLiteral("/image-capture-dialog-exact.png"));
            d->accept();
        });
        const bool doneExact = ImageCapture::run(gl, m_mw, m_outDir);
        ImageCapture::setTestSavePath(QString());
        ImageCapture::setTestDialogHandler(nullptr);
        const QSize exactOnDisk = QImageReader(outExact).size();
        check(doneExact && exactOnDisk == QSize(1203, 1301) && ratioHidden,
              QStringLiteral("larghezza x altezza: PNG di %1x%2 px (chiesti 1203x1301), menu del rapporto nascosto %3")
                  .arg(exactOnDisk.width()).arg(exactOnDisk.height()).arg(ratioHidden));
        clearImageSettings();
    }

    // DERIVATE IN PIXEL DELLO SCHERMO. La texture Wireframe (Ray Marching) tiene
    // le linee larghe un pixel con fwidth: in un'immagine piu' grande della vista
    // restavano di un pixel dell'immagine, e riportata alla misura dello schermo
    // l'immagine usciva molto piu' scura del display (Gyroid del record DMI).
    // Il record: Wireframe Tunnel, ray marching con la stessa texture Wireframe
    // (records/DMI non e' piu' nella libreria dal 29 novembre 2026).
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Immagine piu' grande della vista: cio' che la texture misura in pixel resta in proporzione =="));
    if (loadRecord(QStringLiteral("records/Rotations/Implicit/Cross Sections/S2xS1/Wireframe Tunnel.json"))) {
        gl->stopAllTimers();
        wait(500);
        auto luma = [](const QImage &im) {
            double sum = 0.0;
            for (int y = 0; y < im.height(); ++y)
                for (int x = 0; x < im.width(); ++x) {
                    const QRgb p = im.pixel(x, y);
                    sum += 0.299 * qRed(p) + 0.587 * qGreen(p) + 0.114 * qBlue(p);
                }
            return sum / std::max(1.0, double(im.width()) * im.height());
        };
        const QImage live = gl->grabFramebuffer().convertToFormat(QImage::Format_RGB32);
        const double vr = double(gl->width()) / double(std::max(1, gl->height()));
        const QSize big = ImageCapture::sizeFor(vr, 2 * std::max(live.width(), live.height()));
        QString e;
        const QImage hi = ImageCapture::render(gl, big, vr, &e);
        if (!live.isNull() && !hi.isNull()) {
            const QImage down = hi.scaled(live.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            const double a = luma(live), b = luma(down);
            check(b > 0.85 * a && b < 1.15 * a,
                  QStringLiteral("immagine %1x%2 (vista %3x%4), riportata alla misura della vista: luminosita' media %5 contro %6 a schermo")
                      .arg(big.width()).arg(big.height()).arg(live.width()).arg(live.height())
                      .arg(b, 0, 'f', 1).arg(a, 0, 'f', 1));
        } else {
            check(false, QStringLiteral("immagine piu' grande della vista: rendering fallito %1").arg(e));
        }
        // IMMAGINE PIU' PICCOLA DELLA VISTA: si disegna alla scala della vista e si
        // riduce (GLWidget::captureRenderSize). Senza, le linee della texture
        // (fwidth) uscivano larghe un terzo di pixel: spezzate e granulose. Il
        // riferimento e' la vista rimpicciolita; si misura la differenza media
        // per pixel, col ricampionamento e senza (setCaptureResampling).
        if (!live.isNull()) {
            const QSize small = ImageCapture::sizeFor(vr, std::max(live.width(), live.height()) / 3);
            const QImage ref = live.scaled(small, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                                   .convertToFormat(QImage::Format_RGB32);
            auto diffTo = [&](const QImage &im) {
                if (im.isNull() || im.size() != ref.size()) return 255.0;
                const QImage a = im.convertToFormat(QImage::Format_RGB32);
                double sum = 0.0;
                for (int y = 0; y < a.height(); ++y)
                    for (int x = 0; x < a.width(); ++x) {
                        const QRgb p = a.pixel(x, y), q = ref.pixel(x, y);
                        sum += (std::abs(qRed(p) - qRed(q)) + std::abs(qGreen(p) - qGreen(q)) + std::abs(qBlue(p) - qBlue(q))) / 3.0;
                    }
                return sum / std::max(1.0, double(a.width()) * a.height());
            };
            const QImage resampled = ImageCapture::render(gl, small, vr, &e);
            gl->setCaptureResampling(false);
            const QImage native = ImageCapture::render(gl, small, vr, &e);
            gl->setCaptureResampling(true);
            resampled.save(m_outDir + QStringLiteral("/image-small-resampled.png"));
            native.save(m_outDir + QStringLiteral("/image-small-native.png"));
            ref.save(m_outDir + QStringLiteral("/image-small-reference.png"));
            const double dr = diffTo(resampled), dn = diffTo(native);
            const double lr = luma(resampled), ln = luma(native), lref = luma(ref);
            check(resampled.size() == small && dr < 0.5 * dn && std::abs(lr - lref) < 0.1 * lref,
                  QStringLiteral("immagine %1x%2 (un terzo della vista): ricampionata, scarto medio dallo schermo rimpicciolito %3 "
                                 "(senza ricampionamento %4), luminosita' %5 contro %6 (senza %7)")
                      .arg(small.width()).arg(small.height()).arg(dr, 0, 'f', 1).arg(dn, 0, 'f', 1)
                      .arg(lr, 0, 'f', 1).arg(lref, 0, 'f', 1).arg(ln, 0, 'f', 1));
        }
        // I VIDEO PIU' PICCOLI DELLA VISTA si ricampionano allo stesso modo: il
        // tempo per fotogramma, 1080p col percorso del recorder (beginHiResCapture,
        // getFrameForVideo), col ricampionamento e senza.
        auto msPerFrame = [&](bool resample) {
            gl->setCaptureResampling(resample);
            gl->beginHiResCapture(1920, 1080);
            gl->getFrameForVideo(1920, 1080, true);   // il primo paga la riconfigurazione
            QElapsedTimer t;
            t.start();
            constexpr int kFrames = 12;
            QSize got;
            for (int i = 0; i < kFrames; ++i) got = gl->getFrameForVideo(1920, 1080, true).size();
            const double ms = double(t.nsecsElapsed()) * 1e-6 / kFrames;
            gl->endHiResCapture();
            gl->setCaptureResampling(true);
            return std::make_pair(ms, got);
        };
        {
            const auto off = msPerFrame(false), on = msPerFrame(true);
            const QSize drawn = gl->captureRenderSize(QSize(1920, 1080), 1.0f);
            check(on.second == QSize(1920, 1080) && off.second == QSize(1920, 1080),
                  QStringLiteral("video 1920x1080 da una vista %1x%2 (Wireframe Tunnel, ray marching): disegnato a %3x%4 e ridotto, "
                                 "%5 ms per fotogramma contro %6 senza ricampionamento (x%7)")
                      .arg(live.width()).arg(live.height()).arg(drawn.width()).arg(drawn.height())
                      .arg(on.first, 0, 'f', 1).arg(off.first, 0, 'f', 1).arg(on.first / std::max(0.001, off.first), 0, 'f', 2));
        }
#ifdef Q_OS_MACOS
        // L'ESPORTAZIONE INTERA, come nel recorder: orologi avanti, fotogramma,
        // conversione, encoder nativo (AVFoundation) su un file temporaneo.
        auto exportSeconds = [&](bool resample) {
            const QString out = m_outDir + QStringLiteral("/video-%1.mp4").arg(resample ? QStringLiteral("on") : QStringLiteral("off"));
            QFile::remove(out);
            gl->setCaptureResampling(resample);
            gl->beginHiResCapture(1920, 1080);
            QElapsedTimer t;
            t.start();
            bool ok = NativeVideoEncoder::begin(out, 60, 1920, 1080, QString(), 1.0);
            for (int i = 0; ok && i < 60; ++i) {
                gl->advanceClocksBy(1.0f / 60.0f);
                QImage frame = gl->getFrameForVideo(1920, 1080, true);
                frame.setDevicePixelRatio(1.0);
                if (frame.format() != QImage::Format_RGB32) frame = frame.convertToFormat(QImage::Format_RGB32);
                ok = NativeVideoEncoder::appendFrame(frame);
            }
            ok = NativeVideoEncoder::end() && ok;
            const double sec = double(t.nsecsElapsed()) * 1e-9;
            gl->endHiResCapture();
            gl->setCaptureResampling(true);
            return std::make_pair(ok ? sec : -1.0, QFileInfo(out).size());
        };
        {
            const auto off = exportSeconds(false), on = exportSeconds(true);
            check(on.first > 0.0 && off.first > 0.0 && on.second > 0,
                  QStringLiteral("esportazione video 1080p, 60 fotogrammi (Wireframe Tunnel, ray marching): %1 s col ricampionamento, %2 s senza (x%3)")
                      .arg(on.first, 0, 'f', 2).arg(off.first, 0, 'f', 2).arg(on.first / std::max(0.001, off.first), 0, 'f', 2));
        }
#endif
        if (loadRecord(QStringLiteral("records/Rotations/Parametric/Surfaces/Multi Meshes/Torus Necklace Spin.json"))) {
            gl->stopAllTimers();
            wait(400);
            const auto off = msPerFrame(false), on = msPerFrame(true);
            check(on.second == QSize(1920, 1080),
                  QStringLiteral("video 1920x1080 (Torus Necklace Spin, mesh): %1 ms per fotogramma contro %2 senza ricampionamento (x%3)")
                      .arg(on.first, 0, 'f', 1).arg(off.first, 0, 'f', 1).arg(on.first / std::max(0.001, off.first), 0, 'f', 2));
        }
    }
    // STEREOGRAFICA, LE CORDE OLTRE IL TETTO (14a2a91): oltre il raggio
    // proiettato 12 r ogni punto finisce sulla sfera del tetto, e un triangolo coi
    // vertici li' in direzioni lontane diventava una lastra piatta attraverso la
    // sfera (Clifford Tori Labirinth). Il fragment la scarta. Una mesh fatta
    // apposta (setCustomMesh, punti 4D): un quadrato coi vertici oltre il tetto
    // in direzioni opposte (w = 50) deve sparire; lo stesso quadrato dentro il
    // tetto (w = 0) deve vedersi.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Stereografica: le corde oltre il tetto non si disegnano =="));
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Sphere.json"))) {
        gl->stopAllTimers();
        gl->setProjectionMode(2);
        wait(300);
        const double vr = double(gl->width()) / double(std::max(1, gl->height()));
        int h = int(std::lround(gl->height() * gl->devicePixelRatioF()));
        h -= h % 2;
        const QSize sz(int(std::lround(h * vr)) & ~1, h);
        auto inkWith = [&](float w, const QString &tag) {
            const QVector<QVector<QVector4D>> grid = {
                { QVector4D(1.0f, 0.0f, 0.0f, w), QVector4D(0.0f, 1.0f, 0.0f, w) },
                { QVector4D(0.0f, -1.0f, 0.0f, w), QVector4D(-1.0f, 0.0f, 0.0f, w) } };
            gl->setCustomMesh(grid);
            wait(400);
            QString e;
            const QImage im = ImageCapture::render(gl, sz, vr, &e);
            im.save(m_outDir + QStringLiteral("/stereo-chord-%1.png").arg(tag));
            if (im.isNull()) return qint64(-1);
            const QRgb bg = im.pixel(1, 1);
            qint64 n = 0;
            for (int y = 0; y < im.height(); y += 2)
                for (int x = 0; x < im.width(); x += 2) {
                    const QRgb q = im.pixel(x, y);
                    if (std::abs(qRed(q) - qRed(bg)) + std::abs(qGreen(q) - qGreen(bg)) + std::abs(qBlue(q) - qBlue(bg)) > 30) ++n;
                }
            return n;
        };
        const qint64 inside = inkWith(0.0f, QStringLiteral("inside"));
        const qint64 beyond = inkWith(50.0f, QStringLiteral("beyond"));
        // Le soglie sull'area del QUADRATO dell'altezza: il campo visivo e'
        // fissato in verticale, e il quadrato e' grande uguale a ogni
        // larghezza della finestra. Con l'area dell'immagine intera la soglia
        // cresceva con la larghezza, e alla finestra del 4K (3840x1780,
        // SE_TEST_FULLSCREEN) "dentro" non ci arrivava piu' (13549 pixel
        // contro 17088). Come nella 2.0 (f74edbc).
        const qint64 total = qint64(sz.height() / 2) * (sz.height() / 2);
        check(inside > total / 100 && beyond >= 0 && beyond < total / 1000,
              QStringLiteral("quadrato dentro il tetto: %1 pixel disegnati; coi vertici oltre il tetto in direzioni opposte: "
                             "%2 (la corda non si disegna)").arg(inside).arg(beyond));
        gl->setProjectionMode(1);
    }
    // IL RIQUADRO TRASCINATO (FrameGuide, GLWidget::setCaptureShift): l'immagine
    // e' la parte della vista sotto il riquadro. Prima la logica pura; poi, su
    // ogni scena, lo stesso pezzo di un'immagine col rapporto della vista: larga
    // la meta' col riquadro tutto a destra (a sinistra) e' la sua meta' destra
    // (sinistra); larga il doppio, in basso (in alto), la meta' di sotto (sopra).
    // Mesh, ray marching (anche in stereografica), i cieli a sfera e a cubo:
    // ognuno ricava i raggi a modo suo (u_mvpMatrix, la sua inversa, la matrice
    // dei raggi del cielo).
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Riquadro trascinato: l'immagine e' la parte della vista sotto di lui =="));
    {
        const QSize view(1200, 800);
        const QRect right = ImageCapture::guideRect(view, 1.0, QPointF(1.0, 0.0));
        const QRect left = ImageCapture::guideRect(view, 1.0, QPointF(-1.0, 0.7));    // y non conta
        const QRect bottom = ImageCapture::guideRect(view, 3.0, QPointF(0.4, 1.0));   // x non conta
        const QPointF toRight = ImageCapture::captureShiftFor(1.0, 1.5, QPointF(1.0, 0.0));
        const QPointF toBottom = ImageCapture::captureShiftFor(3.0, 1.5, QPointF(0.0, 1.0));
        check(right == QRect(400, 0, 800, 800) && left == QRect(0, 0, 800, 800) && bottom == QRect(0, 400, 1200, 400)
                  && ImageCapture::guideRect(view, 1.0, QPointF()) == ImageCapture::guideRect(view, 1.0)
                  && qFuzzyCompare(toRight.x(), -0.5) && toRight.y() == 0.0
                  && toBottom.x() == 0.0 && qFuzzyCompare(toBottom.y(), 1.0)
                  && ImageCapture::captureShiftFor(1.0, 1.5, QPointF()).isNull(),
              QStringLiteral("guideRect e captureShiftFor: il riquadro si sposta solo lungo il lato libero, fino ai "
                             "bordi; spostamento in NDC -0.5 a destra (1:1 in 3:2), +1 in basso (3:1 in 3:2), zero al centro"));
    }
    const auto sameAsPart = [&](const QString &what, const QString &tag, bool wider = true) {
        gl->stopAllTimers();
        wait(500);
        const double vr = double(gl->width()) / double(std::max(1, gl->height()));
        // All'altezza della vista (pari), non piu' piccola: qui si verifica lo
        // spostamento del riquadro, e un'immagine piu' piccola della vista verrebbe
        // ricampionata (GLWidget::captureRenderSize), con bordi spostati di un
        // pixel fra intero e pezzi sulle scacchiere a contrasto pieno.
        int h = int(std::lround(gl->height() * gl->devicePixelRatioF()));
        h -= h % 2;
        int w = int(std::lround(h * vr));
        w -= w % 2;
        QString e;
        const QImage full = ImageCapture::render(gl, QSize(w, h), vr, &e);
        if (full.isNull()) {
            check(false, QStringLiteral("%1: rendering col rapporto della vista fallito %2").arg(what, e));
            return;
        }
        full.save(m_outDir + QStringLiteral("/image-frame-%1-full.png").arg(tag));
        // Percentuale di pixel diversi di piu' di 48 livelli in un canale.
        const auto differ = [](const QImage &part, const QImage &whole, const QPoint &at) {
            qint64 n = 0;
            for (int y = 0; y < part.height(); ++y)
                for (int x = 0; x < part.width(); ++x) {
                    const QRgb a = part.pixel(x, y), b = whole.pixel(x + at.x(), y + at.y());
                    if (std::max({ std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)),
                                   std::abs(qBlue(a) - qBlue(b)) }) > 48) ++n;
                }
            return 100.0 * double(n) / std::max(1.0, double(part.width()) * part.height());
        };
        struct Part { QString name; QSize size; double ratio; QPointF position; QPoint at; };
        const QList<Part> parts = {
            { QStringLiteral("destra"), QSize(w / 2, h), vr / 2.0, QPointF(1.0, 0.0), QPoint(w - w / 2, 0) },
            { QStringLiteral("sinistra"), QSize(w / 2, h), vr / 2.0, QPointF(-1.0, 0.0), QPoint(0, 0) },
            { QStringLiteral("sotto"), QSize(w, h / 2), vr * 2.0, QPointF(0.0, 1.0), QPoint(0, h - h / 2) },
            { QStringLiteral("sopra"), QSize(w, h / 2), vr * 2.0, QPointF(0.0, -1.0), QPoint(0, 0) },
        };
        QStringList report, bad;
        for (const Part &p : parts) {
            if (!wider && p.ratio > vr) continue;
            const QImage img = ImageCapture::render(gl, p.size, p.ratio, &e, 1.0, p.position);
            img.save(m_outDir + QStringLiteral("/image-frame-%1-%2.png").arg(tag, p.name));
            const double pct = img.isNull() ? 100.0 : differ(img, full, p.at);
            report << QStringLiteral("%1 %2%").arg(p.name).arg(pct, 0, 'f', 2);
            if (pct > 1.0) bad << p.name;
        }
        // Lo spostamento non resta addosso alla vista.
        const bool reset = gl->m_captureShift.isNull();
        check(bad.isEmpty() && reset,
              QStringLiteral("%1: col riquadro ai bordi l'immagine e' il pezzo della vista sotto di lui (pixel diversi: %2)%3")
                  .arg(what, report.join(QStringLiteral(", ")), reset ? QString() : QStringLiteral("; spostamento rimasto")));
    };
    sameAsPart(QStringLiteral("Gyroid (ray marching)"), QStringLiteral("gyroid"));
    if (loadRecord(QStringLiteral("records/Rotations/Implicit/Cross Sections/S2xS1/Splitting Torus.json"))) {
        sameAsPart(QStringLiteral("Splitting Torus (ray marching, cielo a cubo)"), QStringLiteral("splitting"));
        // In stereografica il ray marching ha un campo visivo suo, fisso (45
        // gradi, raymarch_template.txt): non segue la riduzione del campo
        // verticale delle immagini piu' larghe della vista, gia' a riquadro
        // centrato. Qui si guardano le sole immagini piu' strette.
        gl->setProjectionMode(2);
        sameAsPart(QStringLiteral("Splitting Torus in stereografica (immagini piu' strette della vista)"),
                   QStringLiteral("splitting-stereo"), false);
        gl->setProjectionMode(1);
    }
    if (loadRecord(QStringLiteral("records/Rotations/Parametric/Surfaces/Multi Meshes/Torus Necklace Spin.json")))
        sameAsPart(QStringLiteral("Torus Necklace Spin (mesh, cielo a sfera)"), QStringLiteral("necklace"));
    // LO SFONDO FISSO E LA VISTA 2D: si disegnano a schermo intero senza
    // proiezione e la finestra della cattura la ricevono da
    // GLWidget::captureViewWindow. Prima un'immagine col rapporto diverso
    // dalla vista mostrava lo sfondo (o la texture) intero, stirato sul suo
    // rapporto, e non seguiva il riquadro trascinato. Una scacchiera con le
    // tinte che cambiano lungo u e v: ogni casella e' riconoscibile.
    {
        Ui::MainWindow *ui = m_mw->ui;
        gl->setBackgroundSkyMode(GLWidget::BgFixed);
        gl->setBackgroundFraming(1.0f, QVector2D(), 0.0f);
        gl->loadBackgroundScript(QStringLiteral("return vec3(mod(floor(u * 8.0) + floor(v * 8.0), 2.0), u, v);"));
        gl->setBackgroundTextureEnabled(true);
        wait(600);
        sameAsPart(QStringLiteral("sfondo fisso (scacchiera da script)"), QStringLiteral("bg-fixed"));
        gl->setBackgroundTextureEnabled(false);
        selectTexture(QStringLiteral("textures/Procedurals/Animated Checkerboard.json"));
        wait(600);
        ui->btnFlatPreview->setChecked(true);
        wait(300);
        sameAsPart(QStringLiteral("vista 2D della texture (Animated Checkerboard)"), QStringLiteral("flat"));
        ui->btnFlatPreview->setChecked(false);
        wait(300);
        // Il flusso qui sotto riparte dalla scena di prima, senza texture
        // animata e FERMA: il record fa ripartire la rotazione, e il flusso
        // confronta pixel per pixel il PNG con un secondo scatto.
        loadRecord(QStringLiteral("records/Rotations/Parametric/Surfaces/Multi Meshes/Torus Necklace Spin.json"));
        gl->stopAllTimers();
        wait(500);
    }
    // IL FLUSSO, col riquadro trascinato dal mouse: il dialogo non e' modale,
    // il riquadro riceve il trascinamento, il resto della finestra principale
    // no (un clic sul GO va perso). L'immagine salvata e' quella del riquadro.
    {
        const QString out = m_outDir + QStringLiteral("/image-capture-dragged.png");
        QFile::remove(out);
        // Le chiavi che il dialogo ricorda (come nei flussi qui sopra).
        const auto clearImageSettings = [] {
            QSettings st;
            for (const char *k : { "imagePrintLength", "imagePrintUnit", "imageDpi", "imageSizeMode", "imageLongSide",
                                   "imageRatioIndex", "imageExactW", "imageExactH" })
                st.remove(QString::fromLatin1(k));
        };
        clearImageSettings();
        ImageCapture::setTestSavePath(out);
        QPointF dragged;
        bool goIgnored = false, dialogNonModal = false;
        ImageCapture::setTestDialogHandler([&](QDialog *d) {
            dialogNonModal = !d->isModal() && d->windowModality() == Qt::NonModal;
            // 1:1, piu' stretto della vista: il riquadro si sposta in orizzontale.
            for (QComboBox *c : d->findChildren<QComboBox *>())
                if (c->findText(QStringLiteral("1:1")) >= 0) { c->setCurrentIndex(c->findText(QStringLiteral("1:1"))); break; }
            QCoreApplication::processEvents();
            QWidget *guide = gl->findChild<QWidget *>(QStringLiteral("imageFrameGuide"));
            if (guide) {
                const QPointF from(guide->width() / 2.0, guide->height() / 2.0);
                const QPointF to = from + QPointF(guide->width() / 8.0, 0.0);
                QMouseEvent press(QEvent::MouseButtonPress, from, guide->mapToGlobal(from), Qt::LeftButton,
                                  Qt::LeftButton, Qt::NoModifier);
                QMouseEvent move(QEvent::MouseMove, to, guide->mapToGlobal(to), Qt::NoButton, Qt::LeftButton,
                                 Qt::NoModifier);
                QMouseEvent release(QEvent::MouseButtonRelease, to, guide->mapToGlobal(to), Qt::LeftButton,
                                    Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(guide, &press);
                QCoreApplication::sendEvent(guide, &move);
                QCoreApplication::sendEvent(guide, &release);
                dragged = guide->property("framePosition").toPointF();
                guide->grab().save(m_outDir + QStringLiteral("/image-capture-dragged-guide.png"));
            }
            // Un clic sul GO della finestra principale: col dialogo aperto non arriva.
            QPushButton *go = m_mw->ui->btnStart_2;
            const QString before = go ? go->text() : QString();
            const bool animating = gl->isAnimating();
            if (go) {
                const QPointF c(go->width() / 2.0, go->height() / 2.0);
                QMouseEvent p(QEvent::MouseButtonPress, c, go->mapToGlobal(c), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QMouseEvent r(QEvent::MouseButtonRelease, c, go->mapToGlobal(c), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(go, &p);
                QCoreApplication::sendEvent(go, &r);
                QCoreApplication::processEvents();
                goIgnored = go->text() == before && gl->isAnimating() == animating;
            }
            d->accept();
        });
        const bool done = ImageCapture::run(gl, m_mw, m_outDir);
        ImageCapture::setTestSavePath(QString());
        ImageCapture::setTestDialogHandler(nullptr);
        const QImage saved(out);
        QString e;
        const QImage expected = saved.isNull() ? QImage() : ImageCapture::render(gl, saved.size(), 1.0, &e, 1.0, dragged);
        const QImage centred = saved.isNull() ? QImage() : ImageCapture::render(gl, saved.size(), 1.0, &e);
        const auto same = [](const QImage &a, const QImage &b) {
            return !a.isNull() && a.size() == b.size()
                   && a.convertToFormat(QImage::Format_RGB32) == b.convertToFormat(QImage::Format_RGB32);
        };
        check(done && dialogNonModal && dragged.x() > 0.1 && dragged.y() == 0.0 && goIgnored
                  && same(saved, expected) && !same(saved, centred),
              QStringLiteral("flusso col riquadro trascinato: dialogo non modale %1, riquadro a %2 (trascinato a destra), "
                             "clic sul GO ignorato %3, PNG uguale all'immagine del riquadro %4 e diverso da quella centrata %5")
                  .arg(dialogNonModal).arg(dragged.x(), 0, 'f', 2).arg(goIgnored)
                  .arg(same(saved, expected)).arg(!same(saved, centred)));
        clearImageSettings();
        pressNew();
    }

    // RAY MARCHING NEL TERZO POSTO DI PROJECTION (raymarch_template.txt): i
    // raggi li costruisce lo shader. Fino al 2026-12-09 era una lente
    // stereografica (col campo dello slider dal 2026-11-20: prima fisso a 45
    // gradi, e un'immagine piu' larga della vista mostrava la vista intera
    // invece della fascia del riquadro); ora e' il PANORAMA 360 (decisione
    // dell'utente), dove il campo e' sempre tutta la sfera: lo slider non
    // cambia niente, e la sfera di raggio 1 a distanza 4 occupa 2 asin(1/4)
    // radianti su 2 pi, cioe' asin(1/4) / pi della larghezza.
    if (loadSurface(QStringLiteral("surfaces/Implicit/3D/Sphere.json"))) {
        gl->stopAllTimers();
        const float fov0 = gl->cameraFov();
        gl->setProjectionMode(2);   // il terzo posto: sulle implicite il Panorama
        m_mw->applyCameraFov(45.0f);
        wait(300);
        const double w45 = spanFraction(gl->grabFramebuffer());
        m_mw->applyCameraFov(63.0f);
        wait(300);
        const double w63 = spanFraction(gl->grabFramebuffer());
        const double expected = std::asin(0.25) / M_PI;
        check(gl->panoramaView() && std::abs(w45 - expected) < 0.03 * expected + 0.002 && std::abs(w63 / w45 - 1.0) < 0.01,
              QStringLiteral("Ray Marching nel Panorama: il Fov non cambia l'inquadratura (larghezza della sfera da "
                             "45 a 63 gradi: x%1), la sfera occupa %2 della larghezza (attesa %3)")
                  .arg(w63 / w45, 0, 'f', 3).arg(w45, 0, 'f', 4).arg(expected, 0, 'f', 4));

        // L'immagine 4:1 e' la fascia del riquadro: lo schermo ritagliato e
        // portato alla sua dimensione. La sfera, tagliata sopra e sotto dalla
        // fascia, deve uscire uguale (prima: intera e piccola).
        const double ratio = 4.0;
        const QSize size = ImageCapture::sizeFor(ratio, 1600);
        QString e;
        const QImage cap = ImageCapture::render(gl, size, ratio, &e);
        wait(200);
        const QImage screen = gl->grabFramebuffer().convertToFormat(QImage::Format_RGB32);
        const QRect band = ImageCapture::guideRect(gl->size(), ratio);
        const double dpr = double(screen.width()) / double(std::max(1, gl->width()));
        const QImage crop = screen.copy(QRect(int(std::lround(band.x() * dpr)), int(std::lround(band.y() * dpr)),
                                              int(std::lround(band.width() * dpr)), int(std::lround(band.height() * dpr))))
                                .scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        double diff = 255.0;
        if (!cap.isNull() && cap.size() == crop.size()) {
            const QImage c = cap.convertToFormat(QImage::Format_RGB32);
            qint64 sum = 0;
            for (int y = 0; y < c.height(); ++y)
                for (int x = 0; x < c.width(); ++x) {
                    const QRgb p = c.pixel(x, y), q = crop.pixel(x, y);
                    sum += std::abs(qRed(p) - qRed(q)) + std::abs(qGreen(p) - qGreen(q)) + std::abs(qBlue(p) - qBlue(q));
                }
            diff = double(sum) / (3.0 * double(c.width()) * double(c.height()));
        }
        cap.save(m_outDir + QStringLiteral("/rm-panorama-capture.png"));
        crop.save(m_outDir + QStringLiteral("/rm-panorama-band.png"));
        const double fCap = cap.isNull() ? 0.0 : spanFraction(cap), fBand = spanFraction(crop);
        check(!cap.isNull() && diff < 6.0 && fBand > 0.05 && std::abs(fCap - fBand) < 0.03 * fBand + 0.004,
              QStringLiteral("Ray Marching nel Panorama, immagine 4:1: e' la fascia del riquadro (differenza media "
                             "%1 per canale; larghezza della sfera %2 contro %3 nella fascia) %4")
                  .arg(diff, 0, 'f', 2).arg(fCap, 0, 'f', 3).arg(fBand, 0, 'f', 3).arg(e));
        m_mw->applyCameraFov(fov0);
        gl->setProjectionMode(1);
        pressNew();
    }
    gl->setClocksDrivenByRecorder(false);
}

void ScenarioTest::runVideoFrameScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Video: fotogramma con Screen Upscale e risoluzione fissa =="));
    if (!loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) return;
    gl->stopAllTimers();
    gl->setClocksDrivenByRecorder(true);
    wait(500);
    const double viewAspect = double(gl->width()) / double(std::max(1, gl->height()));
    auto isBlack = [](const QImage &img, int x, int y) { return (img.pixel(x, y) & 0x00ffffff) == 0; };
    // Due formati: 16:9 e quasi quadrato. Il fotogramma deve avere la dimensione
    // chiesta, la vista intera nel mezzo (non a meta' misura: su Retina
    // grabFramebuffer porta devicePixelRatio 2) e le fasce nere dalla parte in cui
    // la vista e' piu' stretta del formato.
    for (const QSize &target : { QSize(1920, 1080), QSize(1200, 1000) }) {
        const QImage img = gl->getFrameForVideo(target.width(), target.height(), false);
        const QString label = QStringLiteral("%1x%2").arg(target.width()).arg(target.height());
        check(img.size() == target && qFuzzyCompare(img.devicePixelRatio(), 1.0),
              QStringLiteral("%1: dimensione del video, devicePixelRatio 1 (%2x%3, dpr %4)")
                  .arg(label).arg(img.width()).arg(img.height()).arg(img.devicePixelRatio()));
        if (img.size() != target) continue;
        const double targetAspect = double(target.width()) / double(target.height());
        const int w = img.width(), h = img.height();
        // La vista intera riempie il lato in cui entra tutta: al centro non e' nero
        // e, dal lato pieno, arriva ai bordi (con la vista a meta' misura no).
        check(!isBlack(img, w / 2, h / 2), QStringLiteral("%1: il centro non e' nero").arg(label));
        if (viewAspect < targetAspect - 0.02) {
            check(isBlack(img, 2, h / 2) && isBlack(img, w - 3, h / 2)
                      && !isBlack(img, w / 2, 2) && !isBlack(img, w / 2, h - 3),
                  QStringLiteral("%1: vista piu' stretta del formato -> fasce nere ai lati, piena in altezza").arg(label));
        } else if (viewAspect > targetAspect + 0.02) {
            check(isBlack(img, w / 2, 2) && isBlack(img, w / 2, h - 3)
                      && !isBlack(img, 2, h / 2) && !isBlack(img, w - 3, h / 2),
                  QStringLiteral("%1: vista piu' larga del formato -> fasce nere sopra e sotto, piena in larghezza").arg(label));
        } else {
            check(!isBlack(img, 2, h / 2) && !isBlack(img, w / 2, 2),
                  QStringLiteral("%1: stesso formato della vista -> nessuna fascia").arg(label));
        }
    }
    // Risoluzione nativa (target non positivo): nessun adattamento, immagine intera.
    {
        const QImage img = gl->getFrameForVideo(-1, -1, false);
        check(!img.isNull() && !isBlack(img, img.width() / 2, img.height() / 2),
              QStringLiteral("dimensione nativa: immagine intera (%1x%2)").arg(img.width()).arg(img.height()));
    }
    gl->setClocksDrivenByRecorder(false);

#if !defined(Q_OS_IOS) && !defined(Q_OS_ANDROID)
    // IL DIALOGO DEL VIDEO SUL DESKTOP: un dialogo solo con tutte le impostazioni
    // (prima fino a sei QInputDialog in fila), che riparte dalle scelte
    // dell'ultima volta; il Downscaling si accende solo quando conta e non e'
    // mai spuntato all'apertura (anche con la vecchia chiave lastRecResample
    // salvata accesa), e si spegne senza spunta. Dopo,
    // il selettore del file. Il REC vero: la scelta Video/Image e il selettore
    // del file li chiude il watcher dei popup (Video, poi Annulla), il dialogo
    // l'handler.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Video: un dialogo solo per le impostazioni (desktop) =="));
    {
        QSettings st;
        st.setValue("lastRecDuration", 7);
        st.setValue("lastRecFPS", 30);
        st.setValue("lastRecResIndex", 0);   // la vista: la riga del Downscaling corta
        st.setValue("lastRecFormat", 1);
        st.setValue("lastRecEngine", 0);
        st.setValue("lastRecResample", true);   // la vecchia preferenza: non deve contare
    }
    // Le finestre modali le chiude il watcher dei popup (Annulla), la scelta
    // Video/Image con m_popupAnswer; questo timer, piu' svelto, le annota soltanto.
    QStringList modalsSeen;
    bool fileDialogSeen = false;
    QTimer observer;
    observer.setInterval(20);
    QObject::connect(&observer, &QTimer::timeout, [&]() {
        QWidget *m = QApplication::activeModalWidget();
        if (!m) return;
        const QString cls = QString::fromLatin1(m->metaObject()->className());
        if (modalsSeen.isEmpty() || modalsSeen.last() != cls) modalsSeen << cls;
        if (qobject_cast<QFileDialog *>(m)) fileDialogSeen = true;
    });
    for (const bool accept : { false, true }) {
        modalsSeen.clear();
        fileDialogSeen = false;
        bool restored = false, gateOk = false, hintVisible = false, checkOk = false;
        QString title, gateText, hintText, checkText;
        VideoRecorder::setTestDialogHandler([&](QDialog *d) {
            m_leaveOpen = d;
            title = d->windowTitle();
            const QList<QSpinBox *> spins = d->findChildren<QSpinBox *>();
            const QList<QComboBox *> combos = d->findChildren<QComboBox *>();
            QCheckBox *chk = d->findChild<QCheckBox *>();
            if (spins.size() != 2 || combos.size() != 3 || !chk) { m_leaveOpen = nullptr; d->reject(); return; }
            QComboBox *res = combos[0], *format = combos[1], *engine = combos[2];
            restored = spins[0]->value() == 7 && spins[1]->value() == 30 && res->currentIndex() == 0
                       && format->currentIndex() == 1 && engine->currentIndex() == 0;
            const bool openedUnchecked = !chk->isChecked();
            // La casella si accende solo col motore nativo e un video piu' piccolo della vista.
            // Si apre sulla vista (riga corta); 1080p la allunga se il video e'
            // piu' piccolo della vista.
            const bool smaller1080 = gl->captureRenderSize(QSize(1920, 1080), 1.0f) != QSize(1920, 1080);
            wait(300);
            const bool onView = chk->isEnabled();
            res->setCurrentIndex(1);
            engine->setCurrentIndex(1);
            const bool onUpscale = chk->isEnabled();
            engine->setCurrentIndex(0);
            const bool on1080 = chk->isEnabled();
            gateOk = on1080 == smaller1080 && !onView && !onUpscale;
            // Accesa si spunta; tornando alla vista si spegne e perde la spunta.
            bool checkable = true;
            if (on1080) {
                chk->setChecked(true);
                checkable = chk->isChecked();
                res->setCurrentIndex(0);
                res->setCurrentIndex(1);
            }
            const bool clearedOff = on1080 ? !chk->isChecked() : true;
            checkOk = openedUnchecked && checkable && clearedOff;
            checkText = QStringLiteral("aperta senza spunta %1, si spunta accesa %2, spenta perde la spunta %3")
                            .arg(openedUnchecked).arg(checkable).arg(clearedOff);
            // Dalla riga corta a quella lunga: il dialogo cresce e la riga si
            // legge tutta (alta quanto chiede alla sua larghezza, sopra i tasti).
            wait(300);
            QLabel *hint = d->findChild<QLabel *>(QStringLiteral("videoResampleHint"));
            QDialogButtonBox *box = d->findChild<QDialogButtonBox *>();
            hintVisible = hint && box && hint->height() >= hint->heightForWidth(hint->width())
                          && hint->geometry().bottom() < box->geometry().top();
            hintText = hint && box ? QStringLiteral("alta %1 su %2, fondo %3, tasti da %4")
                                         .arg(hint->height()).arg(hint->heightForWidth(hint->width()))
                                         .arg(hint->geometry().bottom()).arg(box->geometry().top())
                                   : QStringLiteral("riga o tasti non trovati");
            gateText = QStringLiteral("1080p %1 (piu' piccolo della vista %2), vista %3, Screen Upscale %4")
                           .arg(on1080).arg(smaller1080).arg(onView).arg(onUpscale);
            m_leaveOpen = nullptr;
            if (accept) {
                spins[0]->setValue(9);
                d->accept();
            } else {
                d->reject();
            }
        });
        m_popupAnswer = QStringLiteral("Video");
        observer.start();
        m_mw->m_videoRecorder->toggleRecord();
        observer.stop();
        m_popupAnswer.clear();
        VideoRecorder::setTestDialogHandler(nullptr);
        wait(200);
        const bool noInputDialog = !modalsSeen.contains(QStringLiteral("QInputDialog"));
        const bool recording = m_mw->m_isRecording;
        check(title == QStringLiteral("Capture Video") && restored && noInputDialog,
              QStringLiteral("%1: un dialogo solo (\"%2\"), finestre modali %3; riparte dalle scelte salvate %4")
                  .arg(accept ? QStringLiteral("Capture") : QStringLiteral("Cancel"), title, modalsSeen.join(QStringLiteral(" > ")))
                  .arg(restored));
        check(gateOk, QStringLiteral("Downscaling acceso solo quando conta: %1").arg(gateText));
        check(checkOk, QStringLiteral("Downscaling mai spuntato all'apertura: %1").arg(checkText));
        check(hintVisible, QStringLiteral("la riga del Downscaling si legge tutta quando si allunga (%1)").arg(hintText));
        if (accept) {
            const int saved = QSettings().value("lastRecDuration").toInt();
            check(fileDialogSeen && saved == 9 && !recording,
                  QStringLiteral("Capture apre il selettore del file %1 e salva le scelte (durata %2); Annulla li' non registra %3")
                      .arg(fileDialogSeen).arg(saved).arg(!recording));
        } else {
            check(!fileDialogSeen && !recording,
                  QStringLiteral("Cancel: niente selettore del file %1, nessuna registrazione %2").arg(!fileDialogSeen).arg(!recording));
        }
    }
#endif
    recordingDockChecks();
    recordingControlsChecks();
    recordingRealCheck();
    recordingGeoFlowCheck();
    recordingGeometryClockCheck();
    recordingSoundStartCheck();
}

// L'ATTESA PRIMA DEL REC (segnalata dall'utente, 2026-12-22, come nella 2.0): si chiede
// un video lunghissimo per fermarlo quando si vuole, e con un suono procedurale il
// recorder del Mac ne preparava la colonna sonora per TUTTA la durata prima del primo
// fotogramma. Un suono, 3000 s chiesti, STOP dopo due: parte subito, e nel video il
// suono c'e', lungo quanto le immagini.
void ScenarioTest::recordingSoundStartCheck()
{
    AudioController *audio = m_mw->m_audioController;
    if (!loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) return;
    audio->stopAll();
    m_mw->setScriptText(MainWindow::SlotSound,
                        QStringLiteral("vec2 mainSound(int s, float t) { return vec2(0.2 * sin(TWO_PI * fract(440.0 * "
                                       "float(s % 44100) / 44100.0))); }"));
    setScriptMode(MainWindow::ScriptModeSound);
    m_mw->onRunSoundClicked();
    wait(300);
    const bool playing = audio->isPlaying();
    QElapsedTimer clock;
    qint64 startMs = -1, stopMs = -1;
    clock.start();
    const QString name = QStringLiteral("rec-sound-start.mp4");
    const bool recorded = recordRealVideo(3000, 24, name, [&]() {
        if (startMs < 0) startMs = clock.elapsed();
        if (stopMs < 0 && m_mw->m_renderProgress->value() >= 48) {
            stopMs = clock.elapsed();
            m_mw->m_stopRecordingRequested = true;
        }
    });
    const qint64 endMs = clock.elapsed();
    check(playing && recorded && startMs >= 0 && startMs < 1500,
          QStringLiteral("REC di 3000 s con un suono: la registrazione parte dopo %1 ms (al piu' 1500); STOP a %2, "
                         "video chiuso a %3").arg(startMs).arg(stopMs).arg(endMs));

    // La nota nel file, quando e' chiuso (con ffmpeg finisce in sottofondo).
    for (int i = 0; i < 200 && m_mw->m_isProcessingVideo; ++i) wait(100);
    QAudioFormat fmt;
    fmt.setSampleRate(44100);
    fmt.setChannelCount(1);
    fmt.setSampleFormat(QAudioFormat::Float);
    QVector<float> pcm;
    QAudioDecoder decoder;
    decoder.setAudioFormat(fmt);
    decoder.setSource(QUrl::fromLocalFile(m_outDir + QLatin1Char('/') + name));
    QEventLoop loop;
    QObject::connect(&decoder, &QAudioDecoder::bufferReady, &loop, [&]() {
        const QAudioBuffer b = decoder.read();
        if (b.isValid() && b.format() == fmt) pcm.append(QVector<float>(b.constData<float>(), b.constData<float>() + b.sampleCount()));
    });
    QObject::connect(&decoder, &QAudioDecoder::finished, &loop, &QEventLoop::quit);
    QObject::connect(&decoder, qOverload<QAudioDecoder::Error>(&QAudioDecoder::error), &loop, &QEventLoop::quit);
    QTimer::singleShot(20000, &loop, &QEventLoop::quit);
    decoder.start();
    loop.exec();
    // Quanto c'e' di una frequenza (ampiezza), in tre punti: inizio, meta' e fine.
    const auto level = [&](double hz, int from) {
        const int n = 8820;   // 0.2 s: un numero intero di periodi della nota
        if (from < 0 || from + n > pcm.size()) return 0.0;
        double re = 0.0, im = 0.0;
        for (int i = 0; i < n; ++i) {
            const double a = 2.0 * M_PI * hz * i / 44100.0;
            re += pcm[from + i] * std::cos(a);
            im += pcm[from + i] * std::sin(a);
        }
        return 2.0 * std::hypot(re, im) / n;
    };
    double note = 1.0, other = 0.0;
    for (int from : { 4410, int(pcm.size()) / 2, int(pcm.size()) - 13230 }) {
        note = std::min(note, level(440.0, from));
        other = std::max(other, level(330.0, from));
    }
    const double secs = pcm.size() / 44100.0;
    check(secs > 1.9 && secs < 3.0 && note > 0.15 && other < 0.02,
          QStringLiteral("il suono del video: %1 s, la nota a %2 dall'inizio alla fine (330 Hz, che non c'e': %3)")
              .arg(secs, 0, 'f', 2).arg(note, 0, 'f', 3).arg(other, 0, 'f', 3));
    audio->stopAll();
}

// UN REC VERO su una superficie che gira (segnalato dall'utente, 2026-12-16, come nella
// 2.0): col master su STOP prima, durante la registrazione resta STOP (il recorder ferma
// i moti per i dialoghi e li riaccende: il master va letto dopo); NEW e' spento. Finito
// il REC si riaccende, e il video c'e'.
void ScenarioTest::recordingRealCheck()
{
    GLWidget *gl = m_mw->ui->glWidget;
    if (!loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) return;
    if (!gl->isAnimating()) {
        gl->setSpinSpeed(0.5f);
        m_mw->onStopClicked();
    }
    wait(300);
    const QString before = m_mw->m_btnStart->text();
    QString during;
    bool newOff = false;
    const bool recorded = recordRealVideo(1, 24, QStringLiteral("rec-real.mp4"), [&]() {
        if (!during.isEmpty()) return;
        during = m_mw->m_btnStart->text();
        newOff = !m_mw->m_btnNew->isEnabled();
    });
    const bool backOn = m_mw->m_btnNew->isEnabled();
    check(recorded && before.toUpper() == QLatin1String("STOP") && during.toUpper() == QLatin1String("STOP") && newOff
              && backOn,
          QStringLiteral("REC vero (rec-real.mp4, %1): il master su %2 prima resta %3 durante; NEW spento durante (%4), "
                         "acceso dopo (%5)")
              .arg(recorded).arg(before, during).arg(newOff).arg(backOn));
}

// IL FLUSSO GEODETICO ANIMATO E IL MASTER DURANTE UN REC VERO (come nella 2.0). Il
// flusso lo fa avanzare il loop del recorder, col suo timer dal vivo spento; lo
// STOP del master lo ferma nel video e lo START lo fa ripartire. Prima il recorder
// decideva una volta sola, all'avvio, e lo STOP non lo fermava. Il tempo del
// flusso si legge a cinque passate del loop: STOP alla 3, START alla 8.
void ScenarioTest::recordingGeoFlowCheck()
{
    if (!loadRecord(QStringLiteral("records/Animations/Parametric/Surfaces/Geodesic Flows/Breathing Hyperboloid.json"))) return;
    wait(2500);
    const bool flowing = m_mw->m_geoAnimTimer && m_mw->m_geoAnimTimer->isActive();
    check(flowing, QStringLiteral("REC col flusso animato: Breathing Hyperboloid, il suo flusso gira (t = %1)").arg(m_mw->m_geoTime));
    if (!flowing) return;
    QList<double> times;
    bool liveTimer = false;
    int step = 0;
    bool busy = false;
    const bool recorded = recordRealVideo(3, 24, QStringLiteral("rec-geo-master.mp4"), [&]() {
        if (busy) return;
        busy = true;
        ++step;
        if (step == 2 || step == 5 || step == 7 || step == 10 || step == 12) {
            times << m_mw->m_geoTime;
            liveTimer = liveTimer || m_mw->m_geoAnimTimer->isActive();
        }
        if (step == 3 || step == 8) m_mw->m_btnStart->click();
        busy = false;
    });
    const bool shape = times.size() == 5 && times[1] > times[0] && times[1] == times[2] && times[4] > times[3] + 1e-6
                    && times[3] > times[2];
    QStringList t;
    for (double v : times) t << QString::number(v, 'f', 3);
    const bool after = m_mw->m_geoAnimTimer->isActive();
    check(recorded && shape && !liveTimer && after,
          QStringLiteral("REC col flusso animato, master STOP poi START: fermo fra i due, poi riparte (t %1), timer dal "
                         "vivo spento nel REC %2; dopo il REC gira %3")
              .arg(t.join(QLatin1Char(' '))).arg(!liveTimer).arg(after));
}

// L'OROLOGIO DELLA GEOMETRIA A FINE REC (come nella 2.0): lo stato e' quello lasciato
// coi comandi durante il REC. Prima il recorder lo riaccendeva se era acceso
// all'avvio, e dopo uno STOP del master ripartiva col master su START. La Dynamic
// Mobius Band (t nelle equazioni, e un suono), master STOP a meta'.
void ScenarioTest::recordingGeometryClockCheck()
{
    GLWidget *gl = m_mw->ui->glWidget;
    if (!loadRecord(QLatin1String(kParametricRecord))) return;
    wait(1000);
    if (m_mw->m_btnStart->text().toUpper() == QLatin1String("START")) m_mw->m_btnStart->click();
    wait(500);
    check(gl->isSurfaceAnimating(), QStringLiteral("REC e orologio della geometria: la Dynamic Mobius Band e' animata"));
    if (!gl->isSurfaceAnimating()) return;
    QList<float> times;
    QString masterDuring;
    int step = 0;
    bool busy = false;
    const bool recorded = recordRealVideo(2, 24, QStringLiteral("rec-geom-stop.mp4"), [&]() {
        if (busy) return;
        busy = true;
        ++step;
        if (step == 2 || step == 5 || step == 8) times << gl->m_timeGeom;
        if (step == 3) {
            masterDuring = m_mw->m_btnStart->text();
            m_mw->m_btnStart->click();
        }
        busy = false;
    });
    const bool frozen = times.size() == 3 && times[1] == times[2];
    wait(300);
    // Il record ha un suono: durante il REC non conta per il master (prima lo
    // teneva su START con tutto in moto, e il clic non fermava niente).
    check(recorded && masterDuring.toUpper() == QLatin1String("STOP") && frozen && !gl->isSurfaceAnimating()
              && m_mw->m_btnStart->text().toUpper() == QLatin1String("START"),
          QStringLiteral("REC (record col suono), master su %1 durante, STOP a meta': la geometria si ferma nel video "
                         "(t %2) e resta ferma dopo il REC (orologio %3, master %4)")
              .arg(masterDuring)
              .arg(times.size() == 3 ? QStringLiteral("%1 %2 %3").arg(times[0]).arg(times[1]).arg(times[2]) : QString())
              .arg(gl->isSurfaceAnimating()).arg(m_mw->m_btnStart->text()));
}

bool ScenarioTest::recordRealVideo(int seconds, int fps, const QString &name, const std::function<void()> &during)
{
    const QString file = m_outDir + QLatin1Char('/') + name;
    QFile::remove(file);
    bool dialogOk = false, fileChosen = false, sawRecording = false;
    VideoRecorder::setTestDialogHandler([&](QDialog *d) {
        const QList<QSpinBox *> spins = d->findChildren<QSpinBox *>();
        const QList<QComboBox *> combos = d->findChildren<QComboBox *>();
        if (spins.size() != 2 || combos.size() != 3) { d->reject(); return; }
        spins[0]->setValue(seconds);
        spins[1]->setValue(fps);
        combos[0]->setCurrentIndex(0);   // la vista
        combos[2]->setCurrentIndex(0);   // Native Resolution
        dialogOk = true;
        d->accept();
    });
    QTimer driver;
    driver.setInterval(1);
    QObject::connect(&driver, &QTimer::timeout, [&]() {
        QWidget *modal = QApplication::activeModalWidget();
        // La domanda di sovrascrittura del selettore (un file rimasto con quel nome):
        // si', una volta. Prima il selettore veniva riconfermato a raffica.
        if (auto *mb = qobject_cast<QMessageBox *>(modal); mb && fileChosen && !m_mw->m_isRecording) {
            if (QAbstractButton *yes = mb->button(QMessageBox::Yes)) {
                m_leaveOpen = mb;
                yes->click();
                m_leaveOpen = nullptr;
            }
            return;
        }
        if (auto *fd = qobject_cast<QFileDialog *>(modal); fd && !fileChosen) {
            m_leaveOpen = fd;
            fd->setDirectory(m_outDir);
            // Il nome nel suo campo: selectFile lasciava "NewVideo.mp4".
            if (auto *edit = fd->findChild<QLineEdit *>(QStringLiteral("fileNameEdit"))) edit->setText(name);
            else fd->selectFile(name);
            fileChosen = true;
            QMetaObject::invokeMethod(fd, "accept");   // protetto in QFileDialog: come il tasto Save
            m_leaveOpen = nullptr;
            return;
        }
        if (m_mw->m_isRecording) {
            sawRecording = true;
            if (during) during();
        }
    });
    m_popupAnswer = QStringLiteral("Video");
    driver.start();
    m_mw->m_videoRecorder->toggleRecord();
    driver.stop();
    m_popupAnswer.clear();
    VideoRecorder::setTestDialogHandler(nullptr);
    for (int i = 0; i < 100 && !QFileInfo::exists(file); ++i) wait(100);
    return dialogOk && fileChosen && sawRecording && QFileInfo::exists(file);
}

// I COMANDI DURANTE IL REC (scelta dell'utente, 2026-12-16, come nella 2.0), come li
// mette il recorder (m_isRecording, enterRecordingUi): NEW, RESET e Projection spenti
// col perche' nel tooltip; il master STOP ferma la rotazione e lo START la fa
// ripartire, senza Run; la Library rifiuta con un avviso e la texture resta quella.
// Finito il REC i tasti tornano come prima.
void ScenarioTest::recordingControlsChecks()
{
    GLWidget *gl = m_mw->ui->glWidget;
    if (!loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) return;
    if (!gl->isAnimating()) {
        gl->setSpinSpeed(0.5f);
        m_mw->onStopClicked();
    }
    wait(300);
    m_mw->updateProjectionButtonText();
    const QList<QPushButton *> buttons = { m_mw->m_btnNew, m_mw->m_btnResetView, m_mw->m_btnProjection };
    QStringList tipsBefore;
    for (QPushButton *b : buttons) tipsBefore << b->toolTip();
    const bool turning = gl->isAnimating() && m_mw->m_btnStart->text().toUpper() == QLatin1String("STOP");
    m_mw->m_isRecording = true;
    m_mw->enterRecordingUi(true);
    QStringList on;
    for (QPushButton *b : buttons)
        if (b->isEnabled() || !b->toolTip().contains(QLatin1String("record"))) on << b->text();
    m_mw->m_btnStart->click();
    wait(200);
    const bool stopped = !gl->isAnimating() && m_mw->m_btnStart->text().toUpper() == QLatin1String("START");
    m_mw->m_btnStart->click();
    wait(200);
    const bool restarted = gl->isAnimating() && m_mw->m_btnStart->text().toUpper() == QLatin1String("STOP");
    // Una texture della Library qualunque: rifiutata, quella di prima resta.
    const QString textureBefore = gl->currentTextureCode();
    QString rel;
    for (const LibraryItem &it : m_mw->m_libraryManager.m_textures)
        if (!it.isImage && !it.isImplicitMode && !it.filePath.isEmpty()) {
            rel = QDir::fromNativeSeparators(it.filePath).section(QLatin1Char('/'), -2);
            break;
        }
    m_lastPopup.clear();
    if (!rel.isEmpty()) selectTexture(rel);
    const bool noLoad = !rel.isEmpty() && m_lastPopup.contains(QLatin1String("being recorded"))
                        && gl->currentTextureCode() == textureBefore;
    m_mw->m_isRecording = false;
    m_mw->enterRecordingUi(false);
    QStringList notBack;
    for (int i = 0; i < buttons.size(); ++i)
        if (!buttons[i]->isEnabled() || buttons[i]->toolTip() != tipsBefore[i]) notBack << buttons[i]->text();
    check(turning && on.isEmpty() && stopped && restarted && noLoad && notBack.isEmpty(),
          QStringLiteral("durante il REC: NEW, RESET e Projection spenti col perche' (accesi: %1); il master STOP ferma "
                         "il toro che gira (%2) e lo START lo fa ripartire senza Run (%3); la Library rifiuta %4 con un "
                         "avviso (%5); finito il REC i tasti tornano come prima (diversi: %6)")
              .arg(on.isEmpty() ? QStringLiteral("nessuno") : on.join(QStringLiteral(", "))).arg(stopped).arg(restarted)
              .arg(rel).arg(noLoad).arg(notBack.isEmpty() ? QStringLiteral("nessuno") : notBack.join(QStringLiteral(", "))));
}

// I DOCK DURANTE IL REC (scelta dell'utente, 2026-12-16, come nella 2.0): la vista non
// si ridisegna, e un dock chiuso lasciava sporca la sua striscia. Il blocco come lo
// mette il recorder (lockDocksForRecording), coi tasti veri della barra di stato: il
// dock aperto non si chiude ne' dal suo tasto ne' dalla sua X, non si stacca ne' si
// allarga; un altro dock prende il suo posto, largo uguale; la vista non cambia misura.
// Senza dock aperto non se ne apre nessuno. Finito il REC tutto torna come prima.
void ScenarioTest::recordingDockChecks()
{
    GLWidget *gl = m_mw->ui->glWidget;
    Ui::MainWindow *ui = m_mw->ui;
    const auto button = [&](const QString &text) -> QPushButton * {
        for (QPushButton *b : ui->statusbar->findChildren<QPushButton *>())
            if (b->text() == text) return b;
        return nullptr;
    };
    QPushButton *b3D = button(QStringLiteral("3D View")), *bRen = button(QStringLiteral("Renderer")),
                *bLib = button(QStringLiteral("Library"));
    if (!b3D || !bRen || !bLib) {
        check(false, QStringLiteral("REC e dock: tasti 3D View, Renderer e Library non trovati"));
        return;
    }
    for (QDockWidget *d : m_mw->recordingDocks()) d->close();
    b3D->click();
    wait(400);
    const QSize view = gl->size();
    const int width = ui->dock3D->width();
    m_mw->lockDocksForRecording(true);
    b3D->click();            // lo chiuderebbe
    ui->dock3D->close();     // la X del dock: senza DockWidgetClosable non chiude
    wait(300);
    const bool stays = ui->dock3D->isVisible() && gl->size() == view;
    const bool fixed = ui->dock3D->features() == QDockWidget::NoDockWidgetFeatures
                       && ui->dock3D->minimumWidth() == width && ui->dock3D->maximumWidth() == width;
    bRen->click();
    wait(400);
    const bool swapped = ui->dockRenders->isVisible() && !ui->dock3D->isVisible()
                         && ui->dockRenders->width() == width && gl->size() == view;
    const QSize during = gl->size();
    m_mw->lockDocksForRecording(false);
    const bool free = ui->dockRenders->features() == QDockWidget::DockWidgetClosable;
    bRen->click();
    wait(400);
    const bool closes = !ui->dockRenders->isVisible() && gl->width() > view.width();
    check(stays && fixed && swapped && free && closes,
          QStringLiteral("REC con un dock aperto: non si chiude dal suo tasto ne' dalla sua X (%1), senza staccarsi ne' "
                         "ridimensionarsi (%2); si passa a Renderer, largo uguale, e la vista resta %3x%4 (%5, %6x%7); "
                         "finito il REC il dock e' di nuovo libero (%8) e si chiude (%9)")
              .arg(stays).arg(fixed).arg(view.width()).arg(view.height()).arg(swapped).arg(during.width())
              .arg(during.height()).arg(free).arg(closes));
    // Senza dock aperto: nessuno si apre.
    const QSize bare = gl->size();
    m_mw->lockDocksForRecording(true);
    bLib->click();
    wait(300);
    bool none = true;
    for (QDockWidget *d : m_mw->recordingDocks()) none = none && !d->isVisible();
    m_mw->lockDocksForRecording(false);
    check(none && gl->size() == bare,
          QStringLiteral("REC senza dock aperto: Library non ne apre uno, la vista resta %1x%2")
              .arg(bare.width()).arg(bare.height()));
}

// ROLL LEFT / RIGHT A SCENA FERMA. Sulla Shape la camera rolla; sui record
// (Rotations, Paths) col moto fermato i due tasti non facevano nulla
// (segnalato dall'utente su Calabi-Yau e Brieskorn-Pham). Si tiene premuto
// Roll Left come l'utente e si guarda se il fotogramma cambia.
void ScenarioTest::runPathUpScenarios()
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Path 4D: l'alto della camera dopo un salto delle equazioni (Klein Racing, gamma) =="));
    m_discardOnPrompt = true;
    if (!loadRecord(QStringLiteral("records/Paths/Parametric/Surfaces/Equations/S2xS1/Klein Racing.json"))) return;
    wait(800);
    const auto text3 = [](const QVector3D &v) {
        return QStringLiteral("(%1, %2, %3)").arg(v.x(), 0, 'f', 3).arg(v.y(), 0, 'f', 3).arg(v.z(), 0, 'f', 3);
    };
    // L'alto che il path darebbe da solo a questo t: l'anti-ribaltamento
    // riarmato (come dopo un reset della vista), due passi allo stesso t (la
    // proiezione usa l'osservatore di prima). Poi si rimette la camera com'era.
    const auto naturalUp = [&]() {
        const QVector3D last = gl->m_lastValidUp;
        const bool first = gl->m_isFirstPathRun;
        const float t = m_mw->m_paths->time(CameraPaths::Path4D);
        gl->m_isFirstPathRun = true;
        m_mw->m_paths->applyCameraAt(CameraPaths::Path4D, t);
        m_mw->m_paths->applyCameraAt(CameraPaths::Path4D, t);
        const QVector3D up = gl->m_pathUp;
        gl->m_lastValidUp = last;
        gl->m_isFirstPathRun = first;
        m_mw->m_paths->applyCameraAt(CameraPaths::Path4D, t);
        return up;
    };
    check(m_mw->pathRunning(CameraPaths::Path4D), QStringLiteral("Klein Racing: path 4D in corsa"));
    const QVector3D shown0 = gl->m_pathUp, natural0 = naturalUp();
    check(QVector3D::dotProduct(shown0, natural0) > 0.9f,
          QStringLiteral("prima di toccare gamma: l'alto mostrato %1 e' quello del path %2")
              .arg(text3(shown0), text3(natural0)));
    typeInField(ui->lineGamma_P, QStringLiteral("t"));
    pressEnter(ui->lineGamma_P);
    wait(1500);   // a meta' giro l'alto del path con gamma = t si rovescia
    typeInField(ui->lineGamma_P, QString());
    pressEnter(ui->lineGamma_P);
    wait(800);
    const QVector3D shown1 = gl->m_pathUp, natural1 = naturalUp();
    check(QVector3D::dotProduct(shown1, natural1) > 0.9f,
          QStringLiteral("gamma = t, Invio, gamma vuoto, Invio -> l'alto mostrato %1 e' ancora quello del path %2 "
                         "(non capovolto)")
              .arg(text3(shown1), text3(natural1)));

    // IL CASO OPPOSTO: con gamma = t l'alto del path si rovescia a meta' giro
    // e la camera, che resta continua, gli e' rovesciata. Un Invio che non
    // cambia niente e uno Stop + Departure non sono salti: resta com'e'.
    typeInField(ui->lineGamma_P, QStringLiteral("t"));
    pressEnter(ui->lineGamma_P);
    bool reversed = false;
    for (int i = 0; i < 60 && !reversed; ++i) {
        reversed = QVector3D::dotProduct(gl->m_pathUp, naturalUp()) < -0.9f;
        if (!reversed) wait(100);
    }
    check(reversed, QStringLiteral("gamma = t: la camera arriva rovesciata rispetto all'alto del path (continua)"));
    if (reversed) {
        pressEnter(ui->lineGamma_P);
        check(QVector3D::dotProduct(gl->m_pathUp, naturalUp()) < -0.9f,
              QStringLiteral("Invio senza modifiche -> la camera non si gira (%1)").arg(text3(gl->m_pathUp)));
        m_mw->onDepartureClicked();   // fermo
        wait(200);
        m_mw->onDepartureClicked();   // e via
        wait(300);
        check(QVector3D::dotProduct(gl->m_pathUp, naturalUp()) < -0.9f,
              QStringLiteral("Stop e Departure senza modifiche -> la camera non si gira (%1)").arg(text3(gl->m_pathUp)));
    }
    if (m_mw->isAnythingMoving()) m_mw->performMasterStop();
    m_discardOnPrompt = false;
}

void ScenarioTest::runFlatPanScenarios()
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Lo scorrimento col tasto destro in vista 2D: la texture (superficie, immagine, "
                                  "sfondo) segue il puntatore a ogni zoom e rotazione =="));
    const QString kSphere = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Sphere.json");
    const QString kScript = QStringLiteral(
        "return vec3(fract(u * 2.3), fract(v * 1.7), 0.5 + 0.5 * sin(9.0 * u + 5.0 * v));");
    const auto text2 = [](const QPointF &p) {
        return QStringLiteral("(%1, %2)").arg(p.x(), 0, 'f', 2).arg(p.y(), 0, 'f', 2);
    };
    const auto rgbDiff = [](QRgb p, QRgb q) {
        return std::max({ std::abs(qRed(p) - qRed(q)), std::abs(qGreen(p) - qGreen(q)), std::abs(qBlue(p) - qBlue(q)) });
    };
    const auto grab = [gl] { return gl->grabFramebuffer().convertToFormat(QImage::Format_RGB32); };
    const auto click = [this](QAbstractButton *b) { b->click(); wait(200); };
    // Un gesto vero dal centro della vista: press, 6 passi interi (delta
    // multiplo di 6), release.
    const auto drag = [&](Qt::MouseButton button, const QPoint &delta) {
        const QPoint from(gl->width() / 2, gl->height() / 2);
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(from), gl->mapToGlobal(QPointF(from)), button, button,
                          Qt::NoModifier);
        QCoreApplication::sendEvent(gl, &press);
        for (int i = 1; i <= 6; ++i) {
            const QPointF p(from.x() + delta.x() * i / 6, from.y() + delta.y() * i / 6);
            QMouseEvent move(QEvent::MouseMove, p, gl->mapToGlobal(p), Qt::NoButton, button, Qt::NoModifier);
            QCoreApplication::sendEvent(gl, &move);
            wait(20);
        }
        const QPointF to(from + delta);
        QMouseEvent release(QEvent::MouseButtonRelease, to, gl->mapToGlobal(to), button, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(gl, &release);
        wait(150);
    };

    // L'immagine dopo il gesto e' quella di prima spostata di delta: lo scarto
    // medio (in livelli, il canale peggiore) sulla parte comune, e quello senza
    // spostamento, che deve essere grande (la texture si e' mossa davvero).
    struct Match { double aligned = 1e9, still = 0.0; };
    const auto shifted = [&](const QImage &a, const QImage &b, const QPoint &delta) {
        Match m;
        if (a.isNull() || a.size() != b.size()) return m;
        const int ox = qRound(delta.x() * double(a.width()) / gl->width());
        const int oy = qRound(delta.y() * double(a.height()) / gl->height());
        const int margin = 6;
        double sa = 0.0, ss = 0.0;
        qint64 n = 0;
        for (int y = margin + std::abs(oy); y < a.height() - margin - std::abs(oy); y += 3) {
            const QRgb *from = reinterpret_cast<const QRgb *>(a.constScanLine(y - oy));
            const QRgb *same = reinterpret_cast<const QRgb *>(a.constScanLine(y));
            const QRgb *after = reinterpret_cast<const QRgb *>(b.constScanLine(y));
            for (int x = margin + std::abs(ox); x < a.width() - margin - std::abs(ox); x += 3) {
                sa += rgbDiff(from[x - ox], after[x]);
                ss += rgbDiff(same[x], after[x]);
                ++n;
            }
        }
        if (n > 0) { m.aligned = sa / double(n); m.still = ss / double(n); }
        return m;
    };
    const auto flatFollows = [&](const QString &what, const QPoint &delta, const QString &png) {
        m_mw->markSceneClean();
        const QImage a = grab();
        drag(Qt::RightButton, delta);
        const QImage b = grab();
        b.save(m_outDir + QLatin1Char('/') + png);
        const Match m = shifted(a, b, delta);
        check(m.aligned < 1.0 && m.still > 4.0 && m_mw->textureModuleDirty(QString()) && !m_mw->hasUnsavedWork(),
              QStringLiteral("%1: la texture segue il puntatore di %2 (scarto medio %3 livelli, %4 senza spostarla); "
                             "da salvare la texture, non la scena")
                  .arg(what, text2(QPointF(delta))).arg(m.aligned, 0, 'f', 2).arg(m.still, 0, 'f', 1));
    };
    const auto setFraming = [&](float zoom, float rotation) {
        gl->setFlatZoom(zoom);
        gl->setFlatRotation(rotation);
        gl->setFlatPan(0.0f, 0.0f);
        wait(300);
    };

    if (!loadSurface(kSphere)) return;
    setScriptMode(MainWindow::ScriptModeTexture);
    ui->txtScriptEditor->setPlainText(kScript);
    wait(200);
    m_mw->onRunCurrentScript();
    wait(800);
    if (!ui->btnFlatPreview->isEnabled()) {
        check(false, QStringLiteral("2D: il tasto della vista 2D acceso con la texture script"));
        return;
    }
    ui->btnFlatPreview->setChecked(true);
    wait(300);
    setFraming(1.0f, 0.0f);
    check(gl->flatViewTarget() == 0 && gl->flatTextureIsScript(),
          QStringLiteral("2D: la vista mostra la texture script della superficie (bersaglio %1)").arg(gl->flatViewTarget()));
    flatFollows(QStringLiteral("2D, script dritto"), QPoint(84, -48), QStringLiteral("flat-pan-script.png"));
    setFraming(1.7f, 37.0f);
    flatFollows(QStringLiteral("2D, script ruotato di 37 gradi, zoom 1.7"), QPoint(-66, 54),
                QStringLiteral("flat-pan-script-turned.png"));
    {
        const QVector2D pan = gl->getFlatPan();
        const float rot = gl->getFlatRotation();
        drag(Qt::LeftButton, QPoint(60, 0));
        check(gl->getFlatPan() == pan && gl->getFlatRotation() != rot,
              QStringLiteral("2D: il sinistro gira la texture (%1 -> %2 gradi) e non la sposta")
                  .arg(rot).arg(gl->getFlatRotation()));
    }
    ui->btnFlatPreview->setChecked(false);
    wait(300);
    setScriptMode(MainWindow::ScriptModeSurface);

    // L'immagine si stira sulla vista: il dominio e' largo 1, non quanto la vista.
    if (selectTexture(QStringLiteral("textures/Images/14.png"))) {
        ui->btnFlatPreview->setChecked(true);
        wait(300);
        setFraming(1.3f, -24.0f);
        check(!gl->flatTextureIsScript(), QStringLiteral("2D: la vista mostra l'immagine della superficie"));
        flatFollows(QStringLiteral("2D, immagine ruotata di -24 gradi, zoom 1.3"), QPoint(72, 42),
                    QStringLiteral("flat-pan-image.png"));
        ui->btnFlatPreview->setChecked(false);
        wait(300);
    }

    // Lo sfondo: inquadratura sua (m_bgPan), dominio da script.
    gl->setBackgroundSkyMode(GLWidget::BgFixed);
    gl->setBackgroundFraming(1.0f, QVector2D(), 0.0f);
    gl->loadBackgroundScript(kScript);
    gl->setBackgroundTextureEnabled(true);
    wait(600);
    click(ui->radioBackground);
    wait(300);
    setScriptMode(MainWindow::ScriptModeTexture);
    ui->btnFlatPreview->setChecked(true);
    wait(300);
    setFraming(0.8f, 110.0f);
    check(gl->flatViewTarget() == 1 && gl->flatTextureIsScript(),
          QStringLiteral("2D: la vista mostra lo sfondo script (bersaglio %1)").arg(gl->flatViewTarget()));
    flatFollows(QStringLiteral("2D, sfondo ruotato di 110 gradi, zoom 0.8"), QPoint(-54, -60),
                QStringLiteral("flat-pan-background.png"));
    ui->btnFlatPreview->setChecked(false);
    wait(300);
    click(ui->radioSurface);
    wait(300);
    setScriptMode(MainWindow::ScriptModeSurface);
    gl->setBackgroundTextureEnabled(false);
    wait(300);
    m_discardOnPrompt = true;
    pressNew();
    m_discardOnPrompt = false;
}

void ScenarioTest::runDisabledLookScenarios()
{
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Controlli spenti: si vedono spenti =="));
    pressNew();
    auto *ui = m_mw->ui;
    // Sulla parte comune: un'etichetta puo' cambiare larghezza fra le due foto
    // (il layout della riga si ricalcola).
    const auto differing = [](const QImage &a, const QImage &b) {
        int n = 0;
        for (int y = 0; y < std::min(a.height(), b.height()); ++y)
            for (int x = 0; x < std::min(a.width(), b.width()); ++x)
                if (a.pixel(x, y) != b.pixel(x, y)) ++n;
        return n;
    };
    struct Case { const char *name; QWidget *widget; };
    const Case cases[] = {
        { "etichetta (Transparency)", ui->lblTrans },
        { "slider standard (costante A)", ui->aSlider },
        { "slider di colore (R)", ui->sliderR },
        { "slider Shell thickness", ui->shellThicknessSlider },
        { "campo di testo (costante A)", ui->lineA },
        { "campo dell'equazione (X)", ui->lineX },
        { "casella (Texture)", ui->chkBoxTexture },
        { "radio (Basic)", ui->radioBasic },
        { "spinbox (mesh)", ui->spinMeshSel },
        { "albero (Textures)", ui->treeTextures },
        { "slider di valore (Transparency, gia' a posto)", ui->alphaSlider },
        { "pulsante (Departure, gia' a posto)", ui->btnDeparture },
    };
    // Dopo NEW il campo X e' vuoto: un testo per la foto, a segnali fermi.
    const QString xText = ui->lineX->toPlainText();
    {
        const QSignalBlocker blocker(ui->lineX);
        ui->lineX->setPlainText(QStringLiteral("cos(u) * sin(v)"));
    }
    int index = 0;
    for (const Case &c : cases) {
        ++index;
        if (!c.widget) {
            check(false, QStringLiteral("controllo spento: %1 non trovato").arg(QLatin1String(c.name)));
            continue;
        }
        // Acceso davvero: anche i contenitori spenti (la scena vuota di NEW
        // spegne pannelli interi) si accendono per la foto, poi tornano com'erano.
        QList<QWidget *> disabledAncestors;
        for (QWidget *p = c.widget->parentWidget(); p; p = p->parentWidget())
            if (p->testAttribute(Qt::WA_Disabled)) disabledAncestors << p;
        for (QWidget *p : std::as_const(disabledAncestors)) p->setEnabled(true);
        const bool was = !c.widget->testAttribute(Qt::WA_Disabled);
        c.widget->setEnabled(true);
        wait(50);
        const QImage on = c.widget->grab().toImage();
        c.widget->setEnabled(false);
        wait(50);
        const QImage off = c.widget->grab().toImage();
        c.widget->setEnabled(was);
        for (QWidget *p : std::as_const(disabledAncestors)) p->setEnabled(false);
        on.save(m_outDir + QStringLiteral("/disabled-%1-on.png").arg(index, 2, 10, QLatin1Char('0')));
        off.save(m_outDir + QStringLiteral("/disabled-%1-off.png").arg(index, 2, 10, QLatin1Char('0')));
        const int n = differing(on, off);
        check(n >= 20, QStringLiteral("controllo spento diverso dall'acceso: %1 (%2 pixel diversi; disabled-%3-*.png)")
                           .arg(QLatin1String(c.name)).arg(n).arg(index, 2, 10, QLatin1Char('0')));
    }
    {
        const QSignalBlocker blocker(ui->lineX);
        ui->lineX->setPlainText(xText);
    }
    // Il caso tipico, da guardare: le costanti non citate dall'equazione di NEW.
    wait(300);
    ui->dockEquations->grab().save(m_outDir + QStringLiteral("/disabled-dock-equations-constants.png"));
}

// ERGOSPHERE VISTA DA DENTRO L'ERGOREGIONE (2026-11-28): la camera fra il
// limite statico (esterna, trasparente) e l'orizzonte (interna, opaca), che
// guarda il centro (ci si arriva con lo zoom). Prima la marcia dell'esterna proseguiva oltre l'orizzonte,
// dentro |p| < a il raggio di Kerr era rumore (solveQuadraticPos) e il suo
// gradiente dava contatti falsi; la passata dell'orizzonte ripartiva da li',
// dietro di lui, e non lo trovava: a schermo l'ombreggiatura dei punti falsi,
// con righe sottili fra l'uno e l'altro. Ora l'orizzonte si vede, liscio.
// RAGGI CHE PARTONO DENTRO L'ORIZZONTE (2026-11-29, l'utente vedeva ancora
// righe): la camera a meno di 0.3 (il piano vicino) dall'orizzonte, o dentro di
// lui, con lo zoom. La marcia dell'esterna, partita nel campo confuso dentro l'orizzonte,
// dava contatti davanti alla parete (righe punteggiate e un disco scuro: 507
// pixel anomali dall'equatore a 1.75); dove il piano vicino taglia l'orizzonte
// di striscio, verso il polo, la marcia dell'orizzonte esauriva i passi nella
// corda sottile e lungo il taglio restava una striscia senza orizzonte.
void ScenarioTest::runErgosphereInsideScenario()
{
    GLWidget *gl = m_mw->ui->glWidget;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Ergosphere da dentro l'ergoregione e dall'orizzonte: si vede l'orizzonte, senza righe =="));
    if (!loadSurface(QStringLiteral("surfaces/Implicit/3D/Ergosphere.json"))) return;
    gl->stopAllTimers();
    wait(600);
    const QColor bg = QColor::fromRgbF(gl->m_bgColor.x(), gl->m_bgColor.y(), gl->m_bgColor.z());
    // setCameraPosAndDirection3D tiene l'alto su z: le viste qui sotto lo usano tutte.
    const auto look = [&](const QVector3D &pos, const QVector3D &target, const QVector3D &up, const QString &file) {
        Q_UNUSED(up);
        gl->setCameraPosAndDirection3D(pos, target, 0.0f);
        gl->update();
        wait(500);
        const QImage img = gl->grabFramebuffer().convertToFormat(QImage::Format_RGB32);
        img.save(m_outDir + QStringLiteral("/%1.png").arg(file));
        return img;
    };
    // Le righe: pixel che si staccano dai vicini a due passi, quando i due
    // vicini sono simili fra loro. Lo sfondo: quanti pixel lo mostrano.
    const auto checkCovered = [&](const QImage &img, const QString &where) {
        int odd = 0, background = 0, total = 0;
        for (int y = 2; y < img.height() - 2; y += 2) {
            for (int x = 2; x < img.width() - 2; ++x) {
                const QColor c = img.pixelColor(x, y);
                const int g = c.green(), l = img.pixelColor(x - 2, y).green(), r = img.pixelColor(x + 2, y).green();
                if (std::abs(g - (l + r) / 2) > 15 && std::abs(l - r) < 6) ++odd;
                if (std::abs(c.red() - bg.red()) + std::abs(c.green() - bg.green()) + std::abs(c.blue() - bg.blue()) < 12)
                    ++background;
                ++total;
            }
        }
        check(odd == 0 && background < total / 50,
              QStringLiteral("Ergosphere %1: l'orizzonte copre la vista (sfondo in %2 pixel su %3), senza righe "
                             "(%4 pixel anomali)")
                  .arg(where).arg(background).arg(total).arg(odd));
    };
    // All'equatore a 2.1 dal centro (orizzonte a 1.69, limite statico a 2.19),
    // esattamente nel piano e appena sopra.
    for (float zc : { 0.0f, 0.02f }) {
        const QImage img = look(QVector3D(2.1f, 0.0f, zc), QVector3D(0.0f, 0.0f, zc), QVector3D(0.0f, 0.0f, 1.0f),
                                QStringLiteral("ergosphere-inside-%1").arg(int(zc * 100)));
        checkCovered(img, QStringLiteral("dalla camera a 2.1 dal centro, z %1, verso il centro").arg(double(zc)));
    }
    // A 1.75 sull'equatore, 0.055 sopra l'orizzonte: il piano vicino lo taglia.
    checkCovered(look(QVector3D(1.75f, 0.0f, 0.0f), QVector3D(0.0f, 0.0f, 0.0f), QVector3D(0.0f, 0.0f, 1.0f),
                      QStringLiteral("ergosphere-near-cut")),
                 QStringLiteral("dall'equatore a 1.75 (il piano vicino taglia l'orizzonte)"));
    // Dentro l'orizzonte, e dentro il disco |p| < a dove il raggio di Kerr si
    // annulla: si vede la parete da dentro.
    checkCovered(look(QVector3D(1.2f, 0.0f, 0.3f), QVector3D(0.0f, 0.0f, 0.0f), QVector3D(0.0f, 0.0f, 1.0f),
                      QStringLiteral("ergosphere-in-horizon")),
                 QStringLiteral("dalla camera dentro l'orizzonte (1.2, 0, 0.3)"));
    checkCovered(look(QVector3D(0.5f, 0.0f, 0.05f), QVector3D(0.0f, 0.0f, 0.0f), QVector3D(0.0f, 0.0f, 1.0f),
                      QStringLiteral("ergosphere-in-disc")),
                 QStringLiteral("dalla camera nel disco di Kerr (0.5, 0, 0.05)"));
    // A 45 gradi di latitudine, 0.15 sopra l'orizzonte, verso il polo: il piano
    // vicino taglia l'orizzonte di striscio. In ogni colonna, scendendo, una
    // volta comparso l'orizzonte (verde acceso) non torna lo scuro: ne' il
    // limite statico sullo sfondo, ne' lo sfondo.
    {
        const QImage img = look(QVector3D(1.298f, 0.0f, 1.131f), QVector3D(0.0f, 0.0f, 1.5f), QVector3D(0.0f, 0.0f, 1.0f),
                                QStringLiteral("ergosphere-graze-cut"));
        int gaps = 0, columns = 0;
        for (int i = 1; i <= 9; ++i) {
            const int x = img.width() * i / 10;
            bool horizon = false;
            for (int y = 0; y < img.height() / 2; ++y) {
                const int g = img.pixelColor(x, y).green();
                if (g > 120) horizon = true;
                else if (horizon && g < 100) { ++gaps; break; }
            }
            if (horizon) ++columns;
        }
        check(columns == 9 && gaps == 0,
              QStringLiteral("Ergosphere a 45 gradi verso il polo (taglio di striscio): orizzonte senza strisce "
                             "(colonne con l'orizzonte %1 su 9, interrotte %2)").arg(columns).arg(gaps));
    }
}

// IL PANORAMA 360 (decisione dell'utente del 2026-12-09): sulle implicite il
// terzo posto di Projection e' tutta la sfera delle direzioni attorno alla
// camera, equirettangolare (GLWidget::panoramaShaderCode, panoramaView), al
// posto della lente stereografica; sulle mesh resta la stereografica 4D. Una
// sfera di raggio 1 a distanza 4 copre asin(1/4) radianti attorno alla sua
// direzione, cioe' asin(1/4) * W / 2 pi pixel in ogni verso: davanti e' un
// disco al centro, dietro si divide fra i bordi destro e sinistro, sotto e' una
// fascia su tutta la larghezza in fondo. Il cielo (Sphere) segue: girando la
// camera di 90 gradi sul posto tutto il panorama scorre di un quarto di
// larghezza. Porting della sezione della 2.0 (dove l'alto della camera e' y):
// qui la camera la mette setCameraPosAndDirection3D, che tiene l'alto su z, e
// le viste sono quelle della 2.0 girate di 90 gradi attorno a x.
void ScenarioTest::runPanoramaScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    Ui::MainWindow *ui = m_mw->ui;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Panorama 360: il terzo posto di Projection sulle implicite (tutta la sfera delle direzioni) =="));
    if (!loadSurface(QStringLiteral("surfaces/Implicit/3D/Sphere.json"))) return;
    gl->stopAllTimers();
    // Sfera chiara su fondo nero: anche il lato in ombra (luce ambiente) si
    // stacca dal fondo, e il contorno misurato e' quello vero.
    gl->setColor(1.0f, 0.25f, 0.2f);
    gl->setBackgroundColor(Qt::black);
    wait(600);
    const auto isBg = [](QRgb c) { return qRed(c) + qGreen(c) + qBlue(c) < 12; };
    const auto look = [&](const QVector3D &pos, const QVector3D &target, const QString &file) {
        gl->setCameraPosAndDirection3D(pos, target, 0.0f);
        gl->update();
        wait(500);
        const QImage img = gl->grabFramebuffer().convertToFormat(QImage::Format_RGB32);
        img.save(m_outDir + QStringLiteral("/%1.png").arg(file));
        return img;
    };
    // Il riquadro dei pixel non di fondo fra le colonne x0 e x1 (esclusa).
    const auto blob = [&](const QImage &img, int x0, int x1) {
        QRect r;
        for (int y = 0; y < img.height(); ++y) {
            const QRgb *line = reinterpret_cast<const QRgb *>(img.constScanLine(y));
            for (int x = x0; x < x1; ++x)
                if (!isBg(line[x])) r = r.united(QRect(x, y, 1, 1));
        }
        return r;
    };
    const auto rectText = [](const QRect &r) {
        return r.isEmpty() ? QStringLiteral("vuoto")
                           : QStringLiteral("x %1..%2, y %3..%4").arg(r.left()).arg(r.right()).arg(r.top()).arg(r.bottom());
    };

    // IL TASTO: dopo Perspective viene il Panorama, lo slider FOV si spegne.
    for (int k = 0; k < 3 && gl->projectionMode != GLWidget::Perspective4D; ++k) m_mw->toggleProjection();
    m_mw->toggleProjection();
    wait(300);
    {
        const QString label = m_mw->m_btnProjection->text();
        check(gl->projectionMode == GLWidget::PerspectiveWide4D && gl->panoramaView() && label == QLatin1String("Panorama")
                  && !ui->fovSliderMain->isEnabled() && m_mw->m_btnProjection->toolTip().contains(QLatin1String("360")),
              QStringLiteral("implicita: dopo Perspective il tasto dice Panorama (\"%1\"), lo slider FOV e' spento "
                             "(acceso: %2), il tooltip lo spiega")
                  .arg(label).arg(ui->fovSliderMain->isEnabled()));
    }

    // DAVANTI: un disco al centro, alto quanto largo.
    const QImage ahead = look(QVector3D(0.0f, -4.0f, 0.0f), QVector3D(0.0f, 0.0f, 0.0f), QStringLiteral("panorama-ahead"));
    const int W = ahead.width(), H = ahead.height();
    const double rPx = std::asin(0.25) * W / (2.0 * M_PI);
    const double tol = 0.04 * 2.0 * rPx + 4.0;
    {
        const QRect a = blob(ahead, 0, W);
        const double cx = (a.left() + a.right() + 1) / 2.0, cy = (a.top() + a.bottom() + 1) / 2.0;
        check(!a.isEmpty() && std::abs(cx - W / 2.0) < 4.0 && std::abs(cy - H / 2.0) < 4.0
                  && std::abs(a.width() - 2.0 * rPx) < tol && std::abs(a.height() - 2.0 * rPx) < tol,
              QStringLiteral("sfera davanti: un disco al centro largo e alto %1 pixel (%2 nella vista %3x%4)")
                  .arg(2.0 * rPx, 0, 'f', 1).arg(rectText(a)).arg(W).arg(H));
    }

    // DIETRO: meta' disco al bordo sinistro e meta' al destro, niente in mezzo.
    {
        const QImage behind = look(QVector3D(0.0f, -4.0f, 0.0f), QVector3D(0.0f, -8.0f, 0.0f), QStringLiteral("panorama-behind"));
        const QRect l = blob(behind, 0, W / 4), m = blob(behind, W / 4, W - W / 4), r = blob(behind, W - W / 4, W);
        check(!l.isEmpty() && !r.isEmpty() && m.isEmpty() && l.left() == 0 && r.right() == W - 1
                  && std::abs(l.width() - rPx) < tol && std::abs(r.width() - rPx) < tol
                  && std::abs(l.height() - 2.0 * rPx) < tol && std::abs(r.height() - 2.0 * rPx) < tol,
              QStringLiteral("sfera dietro la camera: divisa fra il bordo sinistro (%1) e il destro (%2), larghe %3 "
                             "pixel, niente in mezzo (%4)")
                  .arg(rectText(l), rectText(r)).arg(rPx, 0, 'f', 1).arg(rectText(m)));
    }

    // SOTTO: la sfera al nadir e' una fascia su tutta la larghezza in fondo,
    // dalla latitudine -90 + asin(1/4) gradi in giu'; sopra niente.
    {
        const QImage below = look(QVector3D(0.0f, 0.0f, 4.0f), QVector3D(0.0f, 1.0f, 4.0f), QStringLiteral("panorama-below"));
        const double pxPerRad = W / (2.0 * M_PI);
        const int bandTop = int(std::ceil(H / 2.0 + (M_PI / 2.0 - std::asin(0.25)) * pxPerRad)) + 2;
        const int bandBottom = std::min(H - 1, int(std::floor(H / 2.0 + M_PI / 2.0 * pxPerRad)) - 2);
        const int above = int(H / 2.0 + M_PI / 3.0 * pxPerRad);   // latitudine -60
        if (bandTop > bandBottom) {
            m_lines.append(QStringLiteral("  (fascia del nadir fuori dalla vista %1x%2: verifica saltata)").arg(W).arg(H));
        } else {
            int bandMissing = 0, aboveFilled = 0, samples = 0;
            const int y = (bandTop + bandBottom) / 2;
            for (int x = 0; x < W; x += 8) {
                ++samples;
                if (isBg(below.pixel(x, y))) ++bandMissing;
                if (!isBg(below.pixel(x, above))) ++aboveFilled;
            }
            check(bandMissing == 0 && aboveFilled == 0,
                  QStringLiteral("sfera sotto la camera: fascia piena su tutta la larghezza alla riga %1 (vuoti %2 su %3), "
                                 "niente alla latitudine -60, riga %4 (pieni %5)")
                      .arg(y).arg(bandMissing).arg(samples).arg(above).arg(aboveFilled));
        }
    }

    // IL CIELO: l'immagine 14.png su Sphere. La camera gira di 90 gradi sul
    // posto, attorno al suo alto: la direzione che stava a un quarto della
    // larghezza va al centro, e tutto il panorama (cielo e sfera) scorre di
    // W / 4.
    {
        ui->radioBackground->click();
        wait(200);
        selectTexture(QStringLiteral("textures/Images/14.png"));
        ui->radioBgSphere->click();
        wait(300);
        ui->radioSurface->click();
        wait(200);
        const bool skyOn = gl->isBackgroundTextureEnabled() && gl->backgroundSkyMode() == GLWidget::BgSphere;
        const QImage sky0 = look(QVector3D(0.0f, -4.0f, 0.0f), QVector3D(0.0f, 0.0f, 0.0f), QStringLiteral("panorama-sky-ahead"));
        const QImage sky90 = look(QVector3D(0.0f, -4.0f, 0.0f), QVector3D(-1.0f, -4.0f, 0.0f), QStringLiteral("panorama-sky-turned"));
        const auto match = [&](int shift) {
            int same = 0, all = 0;
            for (int y = 4; y < H - 4; y += 6) {
                for (int x = 0; x < W; x += 6) {
                    const QRgb a = sky90.pixel(x, y), b = sky0.pixel(((x - shift) % W + W) % W, y);
                    ++all;
                    if (std::abs(qRed(a) - qRed(b)) + std::abs(qGreen(a) - qGreen(b)) + std::abs(qBlue(a) - qBlue(b)) < 30)
                        ++same;
                }
            }
            return all > 0 ? double(same) / all : 0.0;
        };
        const double shifted = match(W / 4), unshifted = match(0);
        check(skyOn && shifted > 0.9 && unshifted < 0.6,
              QStringLiteral("cielo Sphere nel Panorama: girata la camera di 90 gradi, il panorama scorre di un quarto "
                             "(uguale spostato %1%, uguale fermo %2%)")
                  .arg(100.0 * shifted, 0, 'f', 1).arg(100.0 * unshifted, 0, 'f', 1));
    }

    // LA PARETE VICINA (segnalazione dell'utente, 2026-12-10): la camera a 0.2
    // dalla sfera, dentro la vecchia partenza dei raggi (0.3). Con quella la
    // parete vicina spariva e dentro il disco si vedeva il lato interno della
    // sfera, separato dal bordo da un salto netto di colore; la superficie
    // vera e' liscia. Lungo otto raggi del disco, dal centro a 9/10 del
    // raggio, il salto piu' grande fra pixel vicini.
    {
        gl->setBackgroundTextureEnabled(false);
        const QImage near = look(QVector3D(0.0f, -1.2f, 0.0f), QVector3D(0.0f, 0.0f, 0.0f), QStringLiteral("panorama-near-wall"));
        const int Wn = near.width(), Hn = near.height();
        const double discPx = std::asin(1.0 / 1.2) * Wn / (2.0 * M_PI);
        int worst = 0;
        for (int k = 0; k < 8; ++k) {
            const double a = k * M_PI / 4.0;
            QRgb prev = near.pixel(Wn / 2, Hn / 2);
            for (int i = 1; i < int(0.9 * discPx); ++i) {
                const int x = Wn / 2 + int(std::lround(i * std::cos(a))), y = Hn / 2 + int(std::lround(i * std::sin(a)));
                if (x < 0 || y < 0 || x >= Wn || y >= Hn) break;
                const QRgb c = near.pixel(x, y);
                worst = std::max(worst, std::abs(qRed(c) - qRed(prev)) + std::abs(qGreen(c) - qGreen(prev))
                                            + std::abs(qBlue(c) - qBlue(prev)));
                prev = c;
            }
        }
        check(worst < 40, QStringLiteral("Panorama, la parete della sfera a 0.2 dalla camera si vede intera: nessun "
                                         "salto di colore nel disco (il piu' grande %1)").arg(worst));
    }

    // FUORI DAL PANORAMA lo slider FOV torna acceso.
    m_mw->toggleProjection();
    wait(200);
    check(gl->projectionMode == GLWidget::Ortho4D && !gl->panoramaView() && ui->fovSliderMain->isEnabled()
              && m_mw->m_btnProjection->text() == QLatin1String("Orthogonal"),
          QStringLiteral("dal Panorama a Orthogonal: lo slider FOV si riaccende (%1)").arg(ui->fovSliderMain->isEnabled()));

    // SULLE MESH il terzo posto resta la stereografica 4D.
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Sphere.json"))) {
        for (int k = 0; k < 3 && gl->projectionMode != GLWidget::PerspectiveWide4D; ++k) m_mw->toggleProjection();
        wait(300);
        check(gl->projectionMode == GLWidget::PerspectiveWide4D && !gl->panoramaView()
                  && m_mw->m_btnProjection->text() == QLatin1String("Stereographic") && ui->fovSliderMain->isEnabled(),
              QStringLiteral("parametrica: il terzo posto resta Stereographic (\"%1\"), slider FOV acceso")
                  .arg(m_mw->m_btnProjection->text()));
    }
    pressNew();

    // LA PARETE VISTA DA DENTRO, TRASPARENTE (2026-12-12): la camera vicino al
    // centro, ogni raggio incontra la sfera e nessun pixel e' dello sfondo. La
    // ricerca delle facce (marchNextLayer) stimava la pendenza col guscio del
    // passo prima e in certe direzioni scavalcava la parete: un buco tondo dal
    // centro in Panorama, falci poco piu' in la' e in Perspective.
    if (loadSurface(QStringLiteral("surfaces/Implicit/3D/Sphere.json"))) {
        gl->stopAllTimers();
        gl->setColor(1.0f, 0.25f, 0.2f);
        gl->setBackgroundColor(Qt::blue);
        gl->setAlpha(0.3f);
        for (int proj : { int(GLWidget::PerspectiveWide4D), int(GLWidget::Perspective4D) }) {
            for (int k = 0; k < 3 && gl->projectionMode != proj; ++k) m_mw->toggleProjection();
            for (const float z : { 0.0f, 0.1f, 0.2f, 0.25f, 0.3f }) {
                gl->setCameraPos(QVector3D(0.0f, 0.0f, z));
                wait(400);
                const QImage img = gl->grabFramebuffer().convertToFormat(QImage::Format_RGB32);
                img.save(m_outDir + QStringLiteral("/inside-transparent-%1-%2.png").arg(proj).arg(int(z * 100)));
                // In Panorama l'immagine e' 2:1: sopra e sotto restano fasce di
                // sfondo. Si guarda la meta' centrale.
                int holes = 0, seen = 0;
                for (int y = img.height() / 4; y < img.height() * 3 / 4; y += 2)
                    for (int x = img.width() / 20; x < img.width() * 19 / 20; x += 2, ++seen) {
                        const QRgb c = img.pixel(x, y);
                        if (qRed(c) < 4 && qGreen(c) < 4 && qBlue(c) > 250) ++holes;
                    }
                check(gl->projectionMode == proj && seen > 1000 && holes == 0,
                      QStringLiteral("sfera trasparente da dentro, %1, a %2 dal centro: la parete copre la vista "
                                     "(%3 punti di sfondo su %4)")
                          .arg(proj == GLWidget::Perspective4D ? QStringLiteral("Perspective") : QStringLiteral("Panorama"))
                          .arg(z).arg(holes).arg(seen));
            }
        }
        gl->setAlpha(1.0f);
        pressNew();
    }
}


// LA LUCE DELLA SUPERFICIE (selettore Lighting del Renderer, SceneState::lightStyle,
// UboData::u_lightStyle; come nella 2.0): Front, la luce frontale delle
// parametriche; Side, le due luci laterali del ray marching. Vale per tutti e due
// i tipi di superficie. Un preset senza la chiave "lighting" si apre con la luce di
// sempre del suo tipo (Front le parametriche, Side il ray marching), e Save la
// scrive solo se diversa. La sfera in ray marching e quella parametrica, con la
// stessa camera, hanno la stessa luce in Front e in Side, in Basic e in Phong
// (sulla sfera l'occlusione del ray marching non toglie niente). Da guardare:
// lighting-*.png.
void ScenarioTest::runLightingScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    QComboBox *combo = m_mw->ui->comboLightStyle;
    const QString kMesh = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Sphere.json");
    const QString kRm = QStringLiteral("surfaces/Implicit/3D/Sphere.json");
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Luce della superficie: Front e Side, parametriche e ray marching =="));
    // I pixel della sfera: diversi dallo sfondo (uniforme, l'angolo).
    const auto sphereMask = [](const QImage &img) {
        std::vector<bool> m(size_t(img.width()) * size_t(img.height()), false);
        const QRgb bg = img.pixel(5, 5);
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x)
                m[size_t(y) * size_t(img.width()) + size_t(x)] = img.pixel(x, y) != bg;
        return m;
    };
    // Colori entro 4/255 dentro il 90% del raggio del disco di a.
    const auto sameColour = [](const QImage &a, const QImage &b, const std::vector<bool> &ma, const std::vector<bool> &mb) {
        int x0 = a.width(), x1 = -1, y0 = a.height(), y1 = -1;
        for (int y = 0; y < a.height(); ++y)
            for (int x = 0; x < a.width(); ++x) {
                const size_t i = size_t(y) * size_t(a.width()) + size_t(x);
                if (i >= ma.size() || !ma[i]) continue;
                x0 = std::min(x0, x); x1 = std::max(x1, x);
                y0 = std::min(y0, y); y1 = std::max(y1, y);
            }
        const double cx = 0.5 * (x0 + x1), cy = 0.5 * (y0 + y1), inner = 0.9 * 0.5 * (x1 - x0);
        int both = 0, close = 0;
        for (int y = 0; y < a.height() && a.size() == b.size(); ++y)
            for (int x = 0; x < a.width(); ++x) {
                const size_t i = size_t(y) * size_t(a.width()) + size_t(x);
                if (i >= ma.size() || i >= mb.size() || !ma[i] || !mb[i]) continue;
                if (std::hypot(x - cx, y - cy) > inner) continue;
                const QRgb p = a.pixel(x, y), q = b.pixel(x, y);
                ++both;
                close += std::max({std::abs(qRed(p) - qRed(q)), std::abs(qGreen(p) - qGreen(q)),
                                   std::abs(qBlue(p) - qBlue(q))}) <= 4 ? 1 : 0;
            }
        return both > 0 ? double(close) / double(both) : 0.0;
    };

    // 1. LA LUCE DI PARTENZA DEL TIPO, e le foto con la stessa camera.
    QImage shots[2][2][2];   // [tipo][luce][phong]
    int startStyle[2] = { -1, -1 }, startCombo[2] = { -1, -1 };
    bool loaded = true;
    for (int kind = 0; kind < 2; ++kind) {
        loaded = loadSurface(kind == 0 ? kMesh : kRm) && loaded;
        startStyle[kind] = gl->lightStyle();
        startCombo[kind] = combo->currentIndex();
        if (gl->isAnimating()) m_mw->onStopClicked();
        gl->setRotationQuat(QQuaternion());
        gl->setCameraPos(QVector3D(0.0f, 0.0f, 4.0f));
        for (int style = 0; style < 2; ++style) {
            combo->setCurrentIndex(style);
            for (int phong = 0; phong < 2; ++phong) {
                gl->setSpecularEnabled(phong == 1);
                wait(400);
                shots[kind][style][phong] = gl->grabFramebuffer();
                shots[kind][style][phong].save(m_outDir + QStringLiteral("/lighting-%1-%2-%3.png")
                                                   .arg(kind ? QStringLiteral("rm") : QStringLiteral("mesh"),
                                                        style ? QStringLiteral("side") : QStringLiteral("front"),
                                                        phong ? QStringLiteral("phong") : QStringLiteral("basic")));
            }
        }
    }
    check(loaded && startStyle[0] == 0 && startCombo[0] == 0 && startStyle[1] == 1 && startCombo[1] == 1,
          QStringLiteral("preset senza la chiave \"lighting\": la sfera parametrica si apre in Front (%1, selettore %2), "
                         "quella in ray marching in Side (%3, selettore %4)")
              .arg(startStyle[0]).arg(startCombo[0]).arg(startStyle[1]).arg(startCombo[1]));

    // 2. LA STESSA LUCE.
    for (int style = 0; style < 2; ++style) {
        const double basic = sameColour(shots[1][style][0], shots[0][style][0], sphereMask(shots[1][style][0]),
                                        sphereMask(shots[0][style][0]));
        const double phong = sameColour(shots[1][style][1], shots[0][style][1], sphereMask(shots[1][style][1]),
                                        sphereMask(shots[0][style][1]));
        check(basic > 0.99 && phong > 0.99,
              QStringLiteral("luce %1: la sfera in ray marching e quella parametrica con la stessa camera hanno la stessa "
                             "luce (colori entro 4/255 dentro il 90% del raggio: %2% in Basic, %3% in Phong; "
                             "lighting-*-%4-*.png)")
                  .arg(style ? QStringLiteral("Side") : QStringLiteral("Front")).arg(100.0 * basic, 0, 'f', 2)
                  .arg(100.0 * phong, 0, 'f', 2).arg(style ? QStringLiteral("side") : QStringLiteral("front")));
    }

    // 3. NEL FILE, NEL LAVORO NON SALVATO, SALVATA E RIAPERTA.
    {
        const auto lightingKey = [&]() {
            return m_mw->m_presetSerializer->buildSurfaceJson(QStringLiteral("L")).value(QLatin1String("lighting")).toString();
        };
        const auto unsaved = [&]() { return m_mw->unsavedKeys().contains(QStringLiteral("scena:lighting")); };
        loadSurface(kMesh);
        m_mw->markSceneClean();
        const QString meshDefault = lightingKey();
        combo->setCurrentIndex(1);
        const QString meshSide = lightingKey();
        const bool dirtySide = unsaved();
        const QJsonObject sideJson = m_mw->m_presetSerializer->buildSurfaceJson(QStringLiteral("Lighting Side"));
        combo->setCurrentIndex(0);
        const bool cleanBack = !unsaved();
        loadSurface(kRm);
        const QString rmDefault = lightingKey();
        combo->setCurrentIndex(0);
        const QString rmFront = lightingKey();
        check(meshDefault.isEmpty() && meshSide == QLatin1String("side") && rmDefault.isEmpty()
                  && rmFront == QLatin1String("front") && dirtySide && cleanBack,
              QStringLiteral("la chiave \"lighting\" solo se la luce non e' quella del tipo (parametrica: '%1', in Side '%2'; "
                             "ray marching: '%3', in Front '%4'); cambiarla e' lavoro non salvato (%5), tornare indietro "
                             "no (%6)")
                  .arg(meshDefault, meshSide, rmDefault, rmFront).arg(dirtySide).arg(cleanBack));
        const QString path = m_outDir + QStringLiteral("/lighting-side.json");
        QFile f(path);
        const bool written = f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(sideJson).toJson()) > 0;
        f.close();
        LibraryManager lm;
        const LibraryItem item = lm.parseJson(path, LibraryType::Surface);
        if (written && !item.name.isEmpty()) m_mw->applySurfaceExample(item);
        wait(1000);
        check(written && gl->lightStyle() == 1 && combo->currentIndex() == 1,
              QStringLiteral("la sfera parametrica salvata in Side e riaperta: Side (%1, selettore %2)")
                  .arg(gl->lightStyle()).arg(combo->currentIndex()));
    }
}

void ScenarioTest::runPoleNormalScenario()
{
    GLWidget *gl = m_mw->ui->glWidget;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Polo della sfera: la normale di ripiego sul polo ha il verso dei vicini (niente anello scuro) =="));
    if (!loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Sphere.json"))) return;
    gl->resetOrientation(GLWidget::Orientation());   // dritta: il polo nord (v = pi/2) verso la camera
    gl->setColor(1.0f, 0.25f, 0.2f);
    gl->stopAllTimers();
    wait(400);
    gl->grabFramebuffer();
    wait(200);
    const QImage img = gl->grabFramebuffer().convertToFormat(QImage::Format_RGB32);
    img.save(m_outDir + QStringLiteral("/pole-normal.png"));
    // La finestra attorno al centro del disco: l'anello stava a un passo di
    // griglia dal polo (3% del raggio della sfera a 100 passi).
    const int cx = img.width() / 2, cy = img.height() / 2, r = std::max(4, img.height() / 40);
    double sum = 0.0;
    int n = 0, minLum = 255;
    for (int y = cy - r; y <= cy + r; ++y)
        for (int x = cx - r; x <= cx + r; ++x) {
            const int lum = qGray(img.pixel(x, y));
            sum += lum;
            ++n;
            minLum = std::min(minLum, lum);
        }
    const double mean = n ? sum / n : 0.0;
    check(mean > 60.0 && minLum > 0.6 * mean,
          QStringLiteral("attorno al polo (finestra di %1 px): luminanza media %2, minima %3")
              .arg(2 * r + 1).arg(mean, 0, 'f', 0).arg(minLum));
}

void ScenarioTest::runRollScenarios()
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Roll Left a scena ferma: Shape e record =="));
    auto changedPct = [](const QImage &a0, const QImage &b0) {
        const QImage a = a0.convertToFormat(QImage::Format_RGB32), b = b0.convertToFormat(QImage::Format_RGB32);
        if (a.size() != b.size() || a.isNull()) return 100.0;
        qint64 diff = 0;
        for (int y = 0; y < a.height(); ++y) {
            const QRgb *pa = reinterpret_cast<const QRgb *>(a.constScanLine(y));
            const QRgb *pb = reinterpret_cast<const QRgb *>(b.constScanLine(y));
            for (int x = 0; x < a.width(); ++x)
                if (qAbs(qGray(pa[x]) - qGray(pb[x])) > 6) ++diff;
        }
        return 100.0 * double(diff) / double(a.width() * a.height());
    };
    int rollSign = 0;   // verso della prima Shape: i record devono girare uguale
    // NON c'e' il record Rotations "Calabi Yau": salva Speed = 1, e il passo dei
    // tasti del dock 3D View (Roll compreso) segue Speed, quindi li' il rollio e'
    // dieci volte piu' lento e sotto la soglia di questo test. E' voluto: Speed
    // regola insieme path e tasti (deciso con l'utente il 2026-11-07).
    struct RollCase { const char *rel; bool record; };
    for (const RollCase &rc : { RollCase{ "surfaces/Parametric/Surfaces/Multi Meshes/R4/Brieskorn-Pham.json", false },
                                RollCase{ "records/Rotations/Parametric/Surfaces/Multi Meshes/Brieskorn-Pham (3,5).json", true },
                                RollCase{ "surfaces/Parametric/Surfaces/Multi Meshes/R4/Calabi-Yau.json", false },
                                RollCase{ "records/Paths/Parametric/Surfaces/Multi Meshes/Calabi-Yau Orbit.json", true } }) {
        const QString rel = QString::fromLatin1(rc.rel);
        if (!(rc.record ? loadRecord(rel) : loadSurface(rel))) continue;
        wait(800);
        // Moto fermato come dall'utente: STOP del master se qualcosa gira.
        auto moving = [this, gl] {
            return gl->isAnimating() || m_mw->pathRunning(CameraPaths::Path3D) || m_mw->pathRunning(CameraPaths::Path4D);
        };
        if (moving()) { m_mw->performMasterStop();  wait(600); }
        const QImage before = gl->grabFramebuffer();
        const float rollBefore = gl->framing().roll;
        const bool enabled = ui->btnRollLeft->isEnabled();
        // 1100 ms: la ripetizione continua parte dopo 400 ms di pressione
        // (connectNavButton), e restano i 700 ms di rollio di prima.
        emit ui->btnRollLeft->pressed();
        wait(1100);
        emit ui->btnRollLeft->released();
        wait(300);
        const QImage after = gl->grabFramebuffer();
        const double pct = changedPct(before, after);
        // Verso della rotazione: orientamento dell'asse principale della
        // figura (momenti del secondo ordine dei pixel diversi dallo sfondo).
        auto axisDeg = [](const QImage &img0) {
            const QImage img = img0.convertToFormat(QImage::Format_RGB32);
            const QRgb bg = img.pixel(0, 0);
            double n = 0, sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
            for (int y = 0; y < img.height(); y += 2) {
                const QRgb *row = reinterpret_cast<const QRgb *>(img.constScanLine(y));
                for (int x = 0; x < img.width(); x += 2) {
                    if (qAbs(qGray(row[x]) - qGray(bg)) <= 10) continue;
                    n += 1; sx += x; sy += y; sxx += double(x) * x; syy += double(y) * y; sxy += double(x) * y;
                }
            }
            if (n < 10) return 0.0;
            const double mx = sx / n, my = sy / n;
            const double cxx = sxx / n - mx * mx, cyy = syy / n - my * my, cxy = sxy / n - mx * my;
            return qRadiansToDegrees(0.5 * std::atan2(2.0 * cxy, cxx - cyy));
        };
        double turn = axisDeg(after) - axisDeg(before);
        while (turn > 90.0) turn -= 180.0;
        while (turn < -90.0) turn += 180.0;
        if (rollSign == 0 && qAbs(turn) > 0.3) rollSign = turn > 0 ? 1 : -1;
        const bool sameWay = rollSign == 0 || qAbs(turn) <= 0.3 || (turn > 0) == (rollSign > 0);
        check(enabled && pct > 1.0 && sameWay,
              QStringLiteral("%1 (%2), moto fermo: Roll Left -> la vista ruota, nel verso della Shape (%3% pixel cambiati, asse %9 gradi, tasto %4, roll %5 -> %6, path %7, animazione %8)")
                  .arg(QFileInfo(rel).baseName(), rc.record ? QStringLiteral("record") : QStringLiteral("Shape"))
                  .arg(pct, 0, 'f', 1).arg(onOff(enabled)).arg(rollBefore, 0, 'f', 1).arg(gl->framing().roll, 0, 'f', 1)
                  .arg(onOff(gl->m_isPathFollowing), onOff(moving())).arg(turn, 0, 'f', 2));
    }

    // UN CLIC = UNO SCATTO (connectNavButton). Prima il timer di ripetizione
    // partiva alla pressione e scattava ogni 30 ms: un clic dava da 1 a 5
    // scatti e non si tornava all'angolo di partenza (T3 Villarceau, Psi).
    // Psi+ e Psi- cliccati una volta ciascuno devono riportare Psi dov'era;
    // tenuto premuto, il tasto deve ancora scorrere.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Tasti a scatto: un clic, uno scatto =="));
    if (loadSurface(QStringLiteral("surfaces/Implicit/Cross Sections/T3.json"))) {
        wait(800);
        if (gl->isAnimating()) { m_mw->performMasterStop(); wait(600); }
        const bool enabled = ui->btnPsiAhead->isEnabled() && ui->btnPsiRear->isEnabled();
        const float step = 2.0f * m_mw->pathSpeed4D();   // rotSpeed di virtualMove
        auto press = [this](QPushButton *b, int ms) {
            emit b->pressed(); wait(ms); emit b->released(); wait(100);
        };
        const float psi0 = gl->getPsi();
        press(ui->btnPsiAhead, 150);   // un clic normale: meno dell'attesa di ripetizione
        const float psi1 = gl->getPsi();
        press(ui->btnPsiRear, 150);
        const float psi2 = gl->getPsi();
        check(enabled && qAbs((psi1 - psi0) - step) < 1e-5f && qAbs(psi2 - psi0) < 1e-5f,
              QStringLiteral("Psi+ poi Psi-, un clic ciascuno: uno scatto e ritorno esatto (passo %1, Psi %2 -> %3 -> %4, tasti %5)")
                  .arg(step, 0, 'f', 4).arg(psi0, 0, 'f', 6).arg(psi1, 0, 'f', 6).arg(psi2, 0, 'f', 6).arg(onOff(enabled)));
        // Tenuto premuto: ripetizione dopo 400 ms, circa 6 scatti in 1 s; con la
        // macchina carica ne arrivano 5. La soglia dice solo che il valore scorre
        // (un clic ne da' uno): con "> 5" falliva sotto carico (29 novembre 2026).
        press(ui->btnPsiAhead, 1000);
        const float steps = step > 0.0f ? (gl->getPsi() - psi2) / step : 0.0f;
        check(enabled && steps > 2.0f,
              QStringLiteral("Psi+ tenuto premuto 1 s: il valore scorre (%1 scatti)").arg(steps, 0, 'f', 1));
    }
}

void ScenarioTest::runShapeBackgroundScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Shape: il colore di sfondo si salva e si riapre =="));
    const QString kTorus = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json");
    const QColor custom(QStringLiteral("#335577"));
    if (loadSurface(kTorus)) {
        // Col grigio di default la chiave non si scrive: le Shape salvate
        // prima restano identiche.
        const QJsonObject plain = m_mw->m_presetSerializer->buildSurfaceJson(QStringLiteral("t"));
        check(!plain.contains(QStringLiteral("background"))
                  && m_mw->m_scene.bgColor.name() == defaultBackgroundColor().name(),
              QStringLiteral("toro, sfondo di default -> nessuna chiave background nella Shape"));

        // Un colore suo: va nella Shape e torna riaprendola (file nel report,
        // mai nella libreria).
        m_mw->m_scene.bgColor = custom;
        gl->setBackgroundColor(custom);
        const QJsonObject json = m_mw->m_presetSerializer->buildSurfaceJson(QStringLiteral("Shape Background"));
        const QString saved = json.value(QStringLiteral("background")).toObject().value(QStringLiteral("color")).toString();
        const QString path = m_outDir + QStringLiteral("/shape-background.json");
        QFile f(path);
        const bool written = f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(json).toJson()) > 0;
        f.close();
        LibraryManager lm;
        const LibraryItem item = lm.parseJson(path, LibraryType::Surface);
        if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Sphere.json")) && written
            && !item.name.isEmpty()) {
            m_mw->applySurfaceExample(item);
            wait(1200);
        }
        check(saved == custom.name() && m_mw->m_scene.bgColor.name() == custom.name(),
              QStringLiteral("sfondo %1 -> salvato nella Shape (%2) e ritrovato riaprendola (%3)")
                  .arg(custom.name(), saved, m_mw->m_scene.bgColor.name()));

        // Una Shape senza la chiave riporta il grigio.
        if (loadSurface(kTorus))
            check(m_mw->m_scene.bgColor.name() == defaultBackgroundColor().name(),
                  QStringLiteral("poi una Shape senza colore di sfondo -> grigio di default (%1)")
                      .arg(m_mw->m_scene.bgColor.name()));
    }
    // FORMA DELLO SFONDO al cambio di preset: una Shape caricata dopo un record
    // con lo sfondo "Sphere" riparte da Fixed, come NEW e come un record senza
    // la chiave. Prima la forma restava quella del record: la texture applicata
    // poi allo sfondo si avvolgeva sul cielo e il Save la scriveva nel record.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Shape: la forma dello sfondo torna Fixed dopo un record Sphere =="));
    if (loadRecord(QStringLiteral("records/Rotations/Parametric/Solid Curves/Single Curves/Torus Knot.json"))) {
        check(gl->backgroundSkyMode() == GLWidget::BgSphere,
              QStringLiteral("record Torus Knot -> forma dello sfondo Sphere (%1)")
                  .arg(GLWidget::bgSkyModeName(gl->backgroundSkyMode())));
        if (loadSurface(kTorus))
            check(gl->backgroundSkyMode() == GLWidget::BgFixed && m_mw->ui->radioBgFixed->isChecked(),
                  QStringLiteral("poi la Shape del toro -> forma Fixed, nel motore e nei radio (%1)")
                      .arg(GLWidget::bgSkyModeName(gl->backgroundSkyMode())));
    }
    // NIENTE DA SALVARE, e la texture dello SFONDO coi SUOI colori. Da una
    // scena vuota la Shape si scriveva con le equazioni vuote (riaperta, il
    // Run del load mostrava un popup); dallo sfondo di default la texture si
    // scriveva col segnaposto "// Texture Preset" (riaperta, il gradiente di
    // ripiego); e la texture di sfondo prendeva i colori della superficie.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Save: niente da salvare; la texture dello sfondo coi suoi colori =="));
    Ui::MainWindow *ui = m_mw->ui;
    auto click = [this](QAbstractButton *b) { b->click(); wait(200); };
    m_discardOnPrompt = true;
    m_mw->onNewSceneClicked();
    m_discardOnPrompt = false;
    wait(500);
    const QString emptyShape = m_outDir + QStringLiteral("/empty-shape.json");
    QFile::remove(emptyShape);
    m_lastPopup.clear();
    m_mw->m_presetSerializer->saveSurface(emptyShape);
    wait(300);
    check(!QFile::exists(emptyShape) && m_lastPopup.contains(QLatin1String("no surface")),
          QStringLiteral("scena vuota -> Save Shape rifiutato (%1)").arg(m_lastPopup));
    check(!ui->radioBorder->isEnabled() && !m_mw->editingBorder(),
          QStringLiteral("scena vuota (NEW): il radio Border e' spento (nessuna superficie)"));
    // Stessa regola per Record e Suono: avviso, non il dialogo di salvataggio.
    {
        const QString emptyRec = m_outDir + QStringLiteral("/empty-record.json");
        QFile::remove(emptyRec);
        m_lastPopup.clear();
        m_mw->m_presetSerializer->saveMotion(emptyRec);
        wait(300);
        check(!QFile::exists(emptyRec) && m_lastPopup.contains(QLatin1String("nothing to save")),
              QStringLiteral("scena vuota -> Save Record rifiutato (%1)").arg(m_lastPopup));
        m_lastPopup.clear();
        m_mw->m_presetSerializer->saveSoundAs(m_outDir, QString());
        wait(300);
        check(m_lastPopup.contains(QLatin1String("no sound to save")),
              QStringLiteral("senza suono -> Save Sound rifiutato (%1)").arg(m_lastPopup));
    }
    click(ui->radioBackground);
    if (!ui->chkBoxTexture->isChecked()) click(ui->chkBoxTexture);   // lo sfondo di default
    const QString defaultBg = m_outDir + QStringLiteral("/default-background.json");
    QFile::remove(defaultBg);
    m_lastPopup.clear();
    m_mw->m_presetSerializer->saveTexture(defaultBg);
    wait(300);
    check(!QFile::exists(defaultBg) && m_lastPopup.contains(QLatin1String("no background texture")),
          QStringLiteral("sfondo di default -> Save Texture rifiutato (%1)").arg(m_lastPopup));
    if (selectTexture(QStringLiteral("textures/Procedurals/Fractals/Mandelbrot.json"))) {
        const QColor c1(QStringLiteral("#aa3311")), c2(QStringLiteral("#113355"));
        m_mw->m_scene.bgTexColor1 = c1;
        m_mw->m_scene.bgTexColor2 = c2;
        gl->setBackgroundTexColors(c1, c2);
        const QString bgPath = m_outDir + QStringLiteral("/background-mandelbrot.json");
        QFile::remove(bgPath);
        m_acceptNextDialog = true;   // il messaggio della texture
        m_mw->m_presetSerializer->saveTexture(bgPath);
        m_acceptNextDialog = false;
        wait(300);
        QFile f(bgPath);
        const QJsonObject json = f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
        f.close();
        check(json.value(QStringLiteral("color1")).toString() == c1.name()
                  && json.value(QStringLiteral("color2")).toString() == c2.name(),
              QStringLiteral("texture di sfondo salvata coi colori dello sfondo (%1, %2)")
                  .arg(json.value(QStringLiteral("color1")).toString(), json.value(QStringLiteral("color2")).toString()));
        // Riaperta sullo sfondo: gli stessi colori.
        m_mw->m_scene.bgTexColor1 = Qt::white;
        LibraryManager lm;
        const LibraryItem item = lm.parseJson(bgPath, LibraryType::Texture);
        if (!item.name.isEmpty()) m_mw->applyLibraryTextureToBackground(item);
        wait(300);
        check(m_mw->m_scene.bgTexColor1.name() == c1.name() && m_mw->m_scene.bgTexColor2.name() == c2.name(),
              QStringLiteral("riaperta sullo sfondo: gli stessi colori (%1, %2)")
                  .arg(m_mw->m_scene.bgTexColor1.name(), m_mw->m_scene.bgTexColor2.name()));
    }
    click(ui->radioSurface);

    // Il clic su un suono GIA' in scena lo toglie; un altro clic lo ricarica.
    {
        const QString kAlps = QStringLiteral("sounds/procedural/Alps.json");
        m_discardOnPrompt = true;
        const bool first = selectSound(kAlps);
        const bool loaded = !m_mw->m_scene.soundScriptText.trimmed().isEmpty();
        selectSound(kAlps);   // secondo clic: lo toglie
        const bool removed = m_mw->m_scene.soundScriptText.trimmed().isEmpty()
                             && m_mw->m_scene.soundLibName.isEmpty()
                             && !(m_mw->m_audioController && m_mw->m_audioController->isPlaying());
        selectSound(kAlps);   // terzo clic: lo ricarica
        const bool again = !m_mw->m_scene.soundScriptText.trimmed().isEmpty();
        m_discardOnPrompt = false;
        if (m_mw->m_audioController) m_mw->m_audioController->stopAll();
        if (first)
            check(loaded && removed && again,
                  QStringLiteral("suono dalla Library: il secondo clic lo toglie, il terzo lo ricarica "
                                 "(caricato %1, tolto %2, ricaricato %3)").arg(loaded).arg(removed).arg(again));
    }

    // RECORD SENZA SUPERFICIE (salvato da NEW col solo sfondo o il solo suono):
    // si apre come la scena vuota di NEW, da qualunque scena. Il Run del load
    // validava equazioni vuote: popup "exactly 2 or 3 valid spatial variables",
    // controlli accesi e, in parametrico, una griglia collassata nell'origine.
    {
        m_lines.append(QString());
        m_lines.append(QStringLiteral("== Record senza superficie: si apre come la scena vuota di NEW =="));
        const QString kBitorus = QStringLiteral("surfaces/Implicit/3D/Bitorus.json");
        auto modeTab = [this, ui](int index) {
            m_discardOnPrompt = true;
            ui->tabModeSelector->setCurrentIndex(index);
            wait(1200);
            m_discardOnPrompt = false;
        };
        auto background = [&]() {
            click(ui->radioBackground);
            if (!ui->chkBoxTexture->isChecked()) click(ui->chkBoxTexture);
            selectTexture(QStringLiteral("textures/Procedurals/Fractals/Mandelbrot.json"));
            wait(300);
            click(ui->radioSurface);
        };
        auto saveRecord = [this](const QString &name) {
            const QString path = m_outDir + QLatin1Char('/') + name;
            QFile::remove(path);
            m_acceptNextDialog = true;   // il dialogo dell'hint
            m_mw->m_presetSerializer->saveMotion(path);
            m_acceptNextDialog = false;
            wait(300);
            check(QFile::exists(path), QStringLiteral("scena vuota -> Save Record: ") + name);
            return path;
        };
        auto reopen = [&](const QString &path, const QString &what, const QString &before,
                          const std::function<bool()> &kept) {
            m_discardOnPrompt = true;
            const bool ready = loadSurface(before);
            m_discardOnPrompt = false;
            if (!ready || !QFile::exists(path)) return;
            LibraryManager lm;
            const LibraryItem item = lm.parseJson(path, LibraryType::Motion);
            const int popups = m_popupsClosed;
            m_lastPopup.clear();
            m_mw->applyMotionExample(item);
            wait(1000);
            const bool noMesh = m_mw->implicitMode() || gl->getEngine()->getIndices().empty();
            check(m_popupsClosed == popups && m_mw->isSceneEmpty() && noMesh && m_mw->m_emptySceneGated && kept(),
                  QStringLiteral("%1, aperto dopo %2 -> scena vuota senza popup (popup %3 [%4], vuota %5, "
                                 "griglia vuota %6, controlli spenti %7, contenuto %8)")
                      .arg(what, before).arg(m_popupsClosed - popups).arg(m_lastPopup)
                      .arg(onOff(m_mw->isSceneEmpty()), onOff(noMesh), onOff(m_mw->m_emptySceneGated), onOff(kept())));
            if (m_mw->m_audioController) m_mw->m_audioController->stopAll();
        };
        auto bgKept = [gl]() { return gl->isBackgroundTextureEnabled(); };
        auto soundKept = [this]() { return !m_mw->m_scene.soundScriptText.trimmed().isEmpty(); };

        modeTab(0);
        pressNew();
        background();
        const QString bgRecord = saveRecord(QStringLiteral("no-surface-background.json"));
        reopen(bgRecord, QStringLiteral("record col solo sfondo"), kTorus, bgKept);
        reopen(bgRecord, QStringLiteral("record col solo sfondo"), kBitorus, bgKept);

        modeTab(0);
        pressNew();
        selectSound(QStringLiteral("sounds/procedural/Alps.json"));
        if (m_mw->m_audioController) m_mw->m_audioController->stopAll();
        m_popupAnswer = QStringLiteral("Keep the sound");   // selectSound lo lascia fermo
        const QString soundRecord = saveRecord(QStringLiteral("no-surface-sound.json"));
        m_popupAnswer.clear();
        reopen(soundRecord, QStringLiteral("record col solo suono"), kTorus, soundKept);

        modeTab(1);
        pressNew();
        background();
        const QString bgRecordRM = saveRecord(QStringLiteral("no-surface-background-rm.json"));
        reopen(bgRecordRM, QStringLiteral("record col solo sfondo, Ray Marching"), kTorus, bgKept);

        modeTab(0);
        pressNew();
    }

    // TEXTURE PROCEDURALI A SCHERMO INTERO E DOCK: lo sfondo fisso e la vista
    // 2D della texture di superficie. Il dominio dello script e' alto 1 e largo
    // quanto le proporzioni della vista A DOCK CHIUSI (setFullViewAspect): a
    // dock chiusi una scacchiera ha le caselle quadrate, con un dock aperto si
    // stringono in larghezza come un'immagine. Prima era il contrario: quadrate
    // solo con la vista quasi quadrata (dock aperto), allungate a dock chiusi
    // (segnalato dall'utente, 11-11, in vista 2D con il dock Script aperto).
    // Da guardare: docks-bg-*.png, docks-flat-*.png.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Texture procedurali a schermo intero: le proporzioni della vista a dock chiusi =="));
    if (loadSurface(kTorus)) {
        Ui::MainWindow *ui = m_mw->ui;
        if (m_mw->editingBackground()) ui->radioSurface->click();
        // Larghezza e altezza medie delle caselle lungo il bordo alto e quello
        // sinistro (sullo sfondo il toro sta al centro): la distanza fra il primo
        // e l'ultimo cambio di colore divisa per le caselle intere che ci stanno.
        // Il canale verde separa le due scacchiere (bianco/nero, verde/nero).
        const auto cells = [](const QImage &img) {
            const auto mean = [&img](bool horizontal) {
                const int n = horizontal ? img.width() : img.height();
                QList<int> edges;
                bool prev = false;
                for (int i = 0; i < n; ++i) {
                    const QColor c = horizontal ? img.pixelColor(i, 3) : img.pixelColor(3, i);
                    const bool light = c.green() > 100;
                    if (i > 0 && light != prev) edges << i;
                    prev = light;
                }
                return edges.size() < 2 ? 0.0 : double(edges.last() - edges.first()) / (edges.size() - 1);
            };
            return QPointF(mean(true), mean(false));
        };
        const auto docks = m_mw->findChildren<QDockWidget*>(QString(), Qt::FindDirectChildrenOnly);
        // Caselle a dock chiusi e poi con `dock` aperto.
        const auto docksCase = [&](const QString &what, const QString &file, QDockWidget *dock) {
            const auto shot = [&](const QString &name) {
                wait(600);
                const QImage img = gl->grabFramebuffer();
                img.save(m_outDir + QStringLiteral("/docks-%1-%2.png").arg(file, name));
                return cells(img);
            };
            for (QDockWidget *d : docks) d->hide();
            const QPointF closed = shot(QStringLiteral("closed"));
            const float closedRef = gl->fullViewAspect();
            const float closedView = float(gl->width()) / float(gl->height());
            dock->show();
            const QPointF open = shot(QStringLiteral("open"));
            const float openRef = gl->fullViewAspect();
            const float openView = float(gl->width()) / float(gl->height());
            for (QDockWidget *d : docks) d->hide();
            wait(300);
            const double closedRatio = closed.y() > 0.0 ? closed.x() / closed.y() : 0.0;
            const double openRatio = open.y() > 0.0 ? open.x() / open.y() : 0.0;
            check(std::abs(closedRatio - 1.0) < 0.05 && std::abs(closedRef - closedView) < 0.01,
                  QStringLiteral("%1, dock chiusi: caselle %2 x %3 px (rapporto %4, atteso 1), proporzioni di riferimento %5 = vista %6")
                      .arg(what).arg(closed.x(), 0, 'f', 1).arg(closed.y(), 0, 'f', 1).arg(closedRatio, 0, 'f', 3)
                      .arg(closedRef, 0, 'f', 3).arg(closedView, 0, 'f', 3));
            const double expected = openView / closedRef;
            check(openView < closedView - 0.05 && std::abs(openRef - closedRef) < 0.01
                      && std::abs(openRatio - expected) < 0.05,
                  QStringLiteral("%1, %2 aperto: caselle %3 x %4 px (rapporto %5, atteso %6 come un'immagine), riferimento %7 (prima %8)")
                      .arg(what, dock->objectName()).arg(open.x(), 0, 'f', 1).arg(open.y(), 0, 'f', 1)
                      .arg(openRatio, 0, 'f', 3).arg(expected, 0, 'f', 3).arg(openRef, 0, 'f', 3).arg(closedRef, 0, 'f', 3));
        };

        gl->setBackgroundSkyMode(GLWidget::BgFixed);
        gl->setBackgroundFraming(1.0f, QVector2D(), 0.0f);
        gl->loadBackgroundScript(QStringLiteral("return vec3(mod(floor(u * 8.0) + floor(v * 8.0), 2.0));"));
        gl->setBackgroundTextureEnabled(true);
        docksCase(QStringLiteral("sfondo fisso"), QStringLiteral("bg"), ui->dockRenders);
        gl->setBackgroundTextureEnabled(false);

        // Il caso segnalato: la scacchiera della libreria sulla superficie,
        // vista 2D, dock Script.
        selectTexture(QStringLiteral("textures/Procedurals/Animated Checkerboard.json"));
        wait(600);
        ui->btnFlatPreview->setChecked(true);
        docksCase(QStringLiteral("vista 2D della superficie"), QStringLiteral("flat"), ui->dockScripts);
        ui->btnFlatPreview->setChecked(false);
        wait(300);
    }
}

void ScenarioTest::runBorderAuditScenarios()
{
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Bordo: audit dei lati coperti su ogni superficie parametrica =="));
    const QString filter = m_only.section(QLatin1Char(':'), 1);
    const QRegularExpression filterRe(filter, QRegularExpression::CaseInsensitiveOption);
    const QStringList rels = presetsWhere([&](const LibraryItem &item, bool isRecord) {
        return !isRecord && !item.isImplicitMode && !item.isTube
               && QDir::fromNativeSeparators(item.filePath).contains(QStringLiteral("/Parametric/"))
               && (filter.isEmpty() || item.filePath.contains(filterRe));
    });
    // LIMITI NOTI, guardati uno per uno: l'esito ESATTO atteso e il perche'.
    // Un altro difetto sullo stesso preset torna un errore; se sparisce, il
    // preset passa come gli altri (e la voce va tolta da qui).
    struct Known { const char *rel; const char *problems; const char *why; };
    // Vuoto dal 10-17: la Dini's Surface (margine sulla propria parte) e la
    // Geodesic Log Sphere (pulizia dei tratti corti) non hanno piu' difetti.
    static const std::vector<Known> kKnown = {};
    int audited = 0, clean = 0;
    for (const QString &rel : rels) {
        if (!loadSurface(rel)) continue;
        QStringList problems;
        QString skipped;
        if (!auditLoadedBorder(rel, &problems, &skipped)) {
            m_lines.append(QStringLiteral("    %1: %2").arg(rel, skipped));
            continue;
        }
        ++audited;
        const Known *known = nullptr;
        for (const Known &k : kKnown)
            if (rel == QLatin1String(k.rel)) known = &k;
        if (known && problems.join(QStringLiteral("; ")) == QLatin1String(known->problems)) {
            ++clean;
            m_lines.append(QStringLiteral("    noto    %1: %2 -- %3").arg(rel, QLatin1String(known->problems),
                                                                       QLatin1String(known->why)));
            continue;
        }
        if (problems.isEmpty()) {
            ++clean;
            m_lines.append(QStringLiteral("    ok      %1").arg(rel));
        } else {
            check(false, QStringLiteral("%1 -> %2").arg(rel, problems.join(QStringLiteral("; "))));
        }
    }
    check(audited > 0 && clean == audited,
          QStringLiteral("superfici parametriche col bordo senza difetti dei lati coperti: %1 su %2 (immagini in border-audit/)")
              .arg(clean).arg(audited));
}

void ScenarioTest::runResetButtonScenarios()
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Tasto RESET: vista e moti alla posa d'apertura =="));
    const float o = GLWidget::kClockOrigin;
    const QString kTorus = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json");
    const QString kAnim  = QString::fromLatin1(kParametricRecord);                     // t, niente rotazioni
    const QString kRot   = QStringLiteral("records/Rotations/Parametric/Surfaces/Equations/Non-orientables/Boy Surface.json");       // rotazioni
    const QString kPath  = QStringLiteral("records/Paths/Parametric/Surfaces/Multi Meshes/Calabi-Yau Orbit.json");      // path 3D
    const QString kMesh  = QStringLiteral("records/Rotations/Parametric/Surfaces/Multi Meshes/Hopf Tori.json");
    const QString kGeo   = QStringLiteral("records/Animations/Parametric/Surfaces/Geodesic Flows/Breathing Hyperboloid.json");

    auto sameCamera = [this, gl]() {
        return (gl->getCameraPos() - m_mw->m_startFraming.cameraPos).length() < 1e-4f;
    };
    auto sameOrientation = [this, gl]() {
        return qFuzzyCompare(gl->getRotationQuat(), m_mw->m_startOrientation.rotation);
    };

    // Scena ferma: nessuna domanda, tornano camera (zoom compreso) e
    // orientamento girato col mouse.
    if (loadSurface(kTorus)) {
        const int popups = m_popupsClosed;
        gl->addObjectRotation(40.0f, 20.0f, 0.0f);
        gl->zoomCamera(1.5f);
        m_mw->onResetClicked();  wait(300);
        check(m_popupsClosed == popups && sameCamera() && sameOrientation(),
              QStringLiteral("superficie ferma -> camera e orientamento d'apertura, senza popup (popup %1)")
                  .arg(m_popupsClosed - popups));
    }

    if (loadRecord(kAnim)) {
        // Camera all'apertura: View non farebbe nulla, quindi niente domanda e
        // i moti ripartono (t dall'origine).
        {
            const int popups = m_popupsClosed;
            wait(400);
            const float gBefore = gl->clockTimes().geom;
            m_mw->onResetClicked();
            const float gAfter = gl->clockTimes().geom;
            check(m_popupsClosed == popups && gBefore > 0.2f && gAfter < 0.2f,
                  QStringLiteral("record animato, camera all'apertura -> Motions senza popup (t %1 -> %2)")
                      .arg(gBefore).arg(gAfter));
        }
        // Annulla: niente cambia, l'animazione prosegue. Con la camera mossa,
        // perche' View abbia qualcosa da fare e il popup compaia.
        gl->zoomCamera(0.5f);
        wait(300);   // l'animazione va avanti: anche i moti hanno da rimettere
        const int popups = m_popupsClosed;
        const float g0 = gl->clockTimes().geom;
        m_mw->onResetClicked();  wait(300);
        // Dal testo: su macOS QMessageBox ignora il titolo della finestra.
        check(m_popupsClosed == popups + 1 && m_lastPopup.contains(QLatin1String("What do you want to reset?"))
                  && gl->clockTimes().geom > g0,
              QStringLiteral("record animato, Annulla -> popup del Reset, t prosegue (%1 -> %2)")
                  .arg(g0).arg(gl->clockTimes().geom));

        // Solo la vista: zoom e FOV tornano, gli orologi non si toccano.
        const int fov0 = ui->fovSliderMain->value();
        gl->zoomCamera(1.5f);
        m_mw->applyCameraFov(fov0 == 80 ? 60.0f : 80.0f);
        const float g1 = gl->clockTimes().geom;
        m_popupAnswer = QStringLiteral("View");
        m_mw->onResetClicked();  wait(300);
        check(gl->clockTimes().geom > g1 && sameCamera() && ui->fovSliderMain->value() == fov0,
              QStringLiteral("View -> zoom e FOV d'apertura (FOV %1), t prosegue (%2 -> %3)")
                  .arg(ui->fovSliderMain->value()).arg(g1).arg(gl->clockTimes().geom));
        checkDirty(QStringLiteral("View dopo zoom e FOV"), false, false, false);

        // Moti in corso: t riparte dall'origine e prosegue.
        // (Camera all'apertura dopo View: nessun popup, i moti direttamente.)
        m_popupAnswer = QStringLiteral("Motions");
        m_mw->onResetClicked();
        m_popupAnswer.clear();
        const float g2 = gl->clockTimes().geom;
        wait(500);
        const float g3 = gl->clockTimes().geom;
        check(g2 < 0.2f && g3 - g2 > 0.3f && gl->isSurfaceAnimating(),
              QStringLiteral("Motions, in moto -> t riparte dall'origine e prosegue (%1, poi %2)")
                  .arg(g2).arg(g3));
        checkDirty(QStringLiteral("Motions"), false, false, false);

        // Moti fermi dal master: t all'origine, e resta li'. Il master e' STOP
        // solo con tutti i moduli accesi: se non lo e', prima li accende.
        if (m_mw->m_btnStart->text() != QLatin1String("STOP")) { m_mw->m_btnStart->click();  wait(300); }
        m_mw->m_btnStart->click();  wait(300);
        m_popupAnswer = QStringLiteral("Both");
        m_mw->onResetClicked();  wait(500);
        m_popupAnswer.clear();
        const GLWidget::ClockTimes c = gl->clockTimes();
        check(c.geom == o && c.tex == o && c.bg == o && !gl->isSurfaceAnimating()
                  && m_mw->m_btnStart->text() == QLatin1String("START"),
              QStringLiteral("Both, master fermo -> orologi all'origine e fermi (%1, %2, %3; master %4)")
                  .arg(c.geom).arg(c.tex).arg(c.bg).arg(m_mw->m_btnStart->text()));
        // Moti gia' all'inizio (fermi), resta solo la vista: niente popup, View.
        {
            gl->zoomCamera(1.0f);
            const int popups = m_popupsClosed;
            m_mw->onResetClicked();  wait(300);
            const GLWidget::ClockTimes c2 = gl->clockTimes();
            check(m_popupsClosed == popups && sameCamera() && c2.geom == o,
                  QStringLiteral("moti gia' all'inizio, camera mossa -> View senza popup (popup %1, t %2)")
                      .arg(m_popupsClosed - popups).arg(c2.geom));
        }
        m_mw->m_btnStart->click();  wait(300);
    }

    // Rotazioni: Motions le rimette alla posa d'apertura e il GO prosegue da li'.
    if (loadRecord(kRot)) {
        // La camera e' all'apertura (gira la superficie): View non farebbe
        // nulla, il RESET rimette i moti senza chiedere.
        const bool turned = !sameOrientation();
        const int popups = m_popupsClosed;
        m_mw->onResetClicked();
        const bool back = sameOrientation();
        wait(500);
        check(m_popupsClosed == popups && turned && back && gl->isAnimating() && !sameOrientation(),
              QStringLiteral("rotazioni, camera all'apertura -> Motions senza popup: posa d'apertura, il GO "
                             "prosegue (girato %1, rimesso %2, gira %3)")
                  .arg(turned).arg(back).arg(gl->isAnimating()));
    }

    // Path: la camera del path torna SUBITO al punto di partenza (in corsa
    // come da fermo), View a path in corsa non gliela toglie.
    if (loadRecord(kPath)) {
        const QVector3D start = gl->getEngine()->evaluatePath3DPosition(0.0f).toVector3D();
        auto atStart = [gl, start]() { return (gl->getCameraPos() - start).length() < 1e-3f; };

        // In corsa, View: la camera resta al path, nessun salto.
        const bool running = m_mw->pathRunning(CameraPaths::Path3D);
        const QVector3D before = gl->getCameraPos();
        m_mw->resetView();
        const bool kept = (gl->getCameraPos() - before).length() < 1e-3f && gl->isPathFollowing();
        check(running && kept, QStringLiteral("path in corsa, View -> la camera resta al path (in corsa %1, ferma %2)")
                                   .arg(running).arg(kept));

        // La camera e' del path, in corsa come da fermo: il RESET fa i moti
        // senza popup (decisione dell'utente, 2026-10-21). In corsa: riparte
        // da capo e prosegue.
        wait(300);
        int popups = m_popupsClosed;
        m_lastPopup.clear();
        m_mw->onResetClicked();
        const bool runStart = atStart() && m_mw->m_paths->time(CameraPaths::Path3D) == 0.0f;
        wait(300);
        check(m_lastPopup.isEmpty() && m_popupsClosed == popups && runStart
                  && m_mw->pathRunning(CameraPaths::Path3D) && !atStart(),
              QStringLiteral("path in corsa, RESET -> nessun popup, camera al punto di partenza, poi prosegue (%1)")
                  .arg(runStart));

        // Fermo: camera al punto di partenza, t = 0, resta fermo; al Departure
        // riparte dall'inizio, senza salti.
        wait(300);
        ui->btnDeparture3D->click();  wait(200);
        const float t0 = m_mw->m_paths->time(CameraPaths::Path3D);
        const bool movedAway = !atStart();
        m_lastPopup.clear();
        m_mw->onResetClicked();  wait(200);
        const float t1 = m_mw->m_paths->time(CameraPaths::Path3D);
        const bool still = !m_mw->pathRunning(CameraPaths::Path3D);
        const bool back = atStart() && gl->isPathFollowing();
        ui->btnDeparture3D->click();  wait(300);
        const float t2 = m_mw->m_paths->time(CameraPaths::Path3D);
        check(m_lastPopup.isEmpty() && t0 > 0.0f && movedAway && t1 == 0.0f && still && back && t2 < t0,
              QStringLiteral("path fermo, RESET -> nessun popup, t %1 -> %2, camera al punto di partenza (%3), "
                             "resta fermo; al Departure riparte dall'inizio (%4)")
                  .arg(t0).arg(t1).arg(back).arg(t2));
    }

    // Fasce: anche gli orologi per-mesh tornano all'origine.
    if (loadRecord(kMesh)) {
        m_mw->resetMotions();
        QStringList bad;
        const auto &parts = gl->getEngine()->getMeshParts();
        for (int i = 0; i < parts.size(); ++i)
            if (parts.at(i).timeTex != 0.0f)
                bad << QStringLiteral("fascia %1 a %2").arg(i + 1).arg(parts.at(i).timeTex);
        check(bad.isEmpty(), QStringLiteral("fasce -> orologi per-mesh all'origine%1")
                                 .arg(bad.isEmpty() ? QString() : QStringLiteral(": ") + bad.join(QStringLiteral("; "))));
    }

    // Flusso geodetico: geoTime a 0, e se scorre continua a scorrere.
    if (loadRecord(kGeo)) {
        const double before = m_mw->m_geoTime;
        const bool flowing = m_mw->isGeodesicMotionActive();
        m_mw->resetMotions();
        const double after = m_mw->m_geoTime;
        wait(500);
        check(before > 0.0 && after == 0.0 && (!flowing || m_mw->m_geoTime > 0.0),
              QStringLiteral("flusso geodetico -> geoTime %1 -> %2, poi %3 (%4)")
                  .arg(before).arg(after).arg(m_mw->m_geoTime)
                  .arg(flowing ? QStringLiteral("in moto") : QStringLiteral("fermo")));
    }

    // SCENA VUOTA DI NEW, nei due modi: START, RESET e Projection lo dicono con
    // lo stesso popup. La proiezione non cambia e la scena resta pulita (prima
    // cambiava, e al preset successivo usciva "vuoi salvare?"); in Ray Marching
    // START diceva che la superficie a schermo era la precedente.
    for (int mode = 0; mode < 2; ++mode) {
        m_discardOnPrompt = true;
        ui->tabModeSelector->setCurrentIndex(mode);
        wait(1500);
        m_discardOnPrompt = false;
        pressNew();
        auto notice = [this](QAbstractButton *b, const char *what) {
            m_lastPopup.clear();
            b->click();
            wait(400);
            return m_lastPopup.contains(QLatin1String(what));
        };
        const int projection = int(gl->projectionMode);
        const bool start = notice(m_mw->m_btnStart, "Nothing to start");
        const bool reset = notice(m_mw->m_btnResetView, "Nothing to reset");
        const bool project = notice(m_mw->m_btnProjection, "Nothing to project");
        const QStringList unsaved = m_mw->unsavedKeys();
        check(start && reset && project && int(gl->projectionMode) == projection && unsaved.isEmpty()
                  && m_mw->m_btnStart->text() == QLatin1String("START"),
              QStringLiteral("%1, scena vuota di NEW -> START %2, RESET %3, Projection %4 col popup; "
                             "proiezione invariata, niente da salvare%5")
                  .arg(mode == 0 ? QStringLiteral("Parametric") : QStringLiteral("Ray Marching"))
                  .arg(start).arg(reset).arg(project)
                  .arg(unsaved.isEmpty() ? QString() : QStringLiteral(" (") + unsaved.join(QStringLiteral(", ")) + QLatin1Char(')')));
    }
    // ...ma con la sola texture di sfondo la proiezione si sceglie (richiesta
    // dell'utente, 2026-11-15): niente popup, il modo cambia; tre clic
    // tornano al modo di partenza.
    {
        pressNew();
        gl->loadBackgroundScript(QStringLiteral("return vec3(uv.x, uv.y, 0.5);"));
        gl->setBackgroundTextureEnabled(true);
        const int projection = int(gl->projectionMode);
        m_lastPopup.clear();
        m_mw->m_btnProjection->click();
        wait(400);
        const bool changed = int(gl->projectionMode) != projection && m_lastPopup.isEmpty();
        m_mw->m_btnProjection->click();
        m_mw->m_btnProjection->click();
        wait(300);
        check(changed && int(gl->projectionMode) == projection,
              QStringLiteral("scena vuota con la sola texture di sfondo: Projection cambia il modo senza popup "
                             "(%1, popup \"%2\"), tre clic tornano al modo di partenza")
                  .arg(changed).arg(m_lastPopup));
        gl->setBackgroundTextureEnabled(false);
    }
    m_discardOnPrompt = true;
    ui->tabModeSelector->setCurrentIndex(0);
    wait(1500);
    m_discardOnPrompt = false;
    m_popupAnswer.clear();   // una risposta senza popup non deve restare in sospeso
    m_popupAnswer.clear();   // una risposta senza popup non deve restare in sospeso

    // RECORD COL PATH, le rotazioni al suo posto, RESET View: la direzione
    // d'apertura, cioe' quella del path al tempo 0. La posa fotografata aveva la
    // posizione del path con la direzione salvata nel file (Gyroid Race: yaw
    // 121,6 invece di -90).
    if (loadRecord(QStringLiteral("records/Paths/Implicit/3D/Gyroid Race.json"))) {
        if (m_mw->pathRunning(CameraPaths::Path3D)) m_mw->onDeparture3DClicked();
        m_mw->m_paths->applyCameraAt(CameraPaths::Path3D, 0.0f);
        const float yaw = gl->getEffectiveCameraYaw(), pitch = gl->getEffectiveCameraPitch();
        gl->setSpinSpeed(0.2f);
        m_mw->onStopClicked();   // GO: le rotazioni subentrano al path
        wait(400);
        m_mw->onStopClicked();
        m_mw->resetView();
        wait(400);
        const float gotYaw = gl->getEffectiveCameraYaw(), gotPitch = gl->getEffectiveCameraPitch();
        check(std::abs(gotYaw - yaw) < 2.0f && std::abs(gotPitch - pitch) < 2.0f,
              QStringLiteral("record col path, GO, RESET View -> direzione d'apertura (yaw %1 contro %2, pitch %3 contro %4)")
                  .arg(gotYaw).arg(yaw).arg(gotPitch).arg(pitch));
    }
}

void ScenarioTest::runResetSceneScenarios()
{
    Ui::MainWindow *ui = m_mw->ui;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Reset della scena = scena di default (MainWindow::defaultScene) =="));
    // La previsione si calcola PRIMA del reset: dipende dalla scena di
    // partenza (al cambio di linguetta alcune parti sopravvivono) e dalle
    // memorie per modalita'. Le derivazioni (costante non usata a 1, limite di
    // un asse non usato vuoto) sono quelle del round-trip.
    auto checkReset = [this](const QString &what, int index, bool loadDefault, bool sameTab,
                             const std::function<void()> &trigger) {
        const MainWindow::SceneState want = m_mw->defaultScene(index, loadDefault, sameTab);
        trigger();
        const QStringList diff = PresetRoundTrip::withoutDerivations(
            PresetRoundTrip::diffScene(want, m_mw->m_scene), m_mw);
        check(diff.isEmpty(), what + (diff.isEmpty() ? QStringLiteral(" -> scena di default")
                                                     : QStringLiteral(" -> diversa: ")
                                                           + diff.join(QStringLiteral("; "))));
    };
    auto modeTab = [this, ui](int index) {
        m_discardOnPrompt = true;
        ui->tabModeSelector->setCurrentIndex(index);  wait(1500);
        m_discardOnPrompt = false;
    };
    auto reclick = [this, ui]() {
        m_discardOnPrompt = true;
        emit ui->tabModeSelector->tabBar()->tabBarClicked(ui->tabModeSelector->currentIndex());
        wait(1500);
        m_discardOnPrompt = false;
    };
    const QString kParam = QString::fromLatin1(kParametricRecord);
    const QString kRM = QString::fromLatin1(kImplicitRecord);
    const QString kCS = QStringLiteral("records/Paths/Implicit/Cross Sections/KxS1/KxS1 Projected from R5.json");

    if (loadRecord(kParam))
        checkReset(QStringLiteral("record parametrico, linguetta Ray Marching"), 1, true, false,
                   [&] { modeTab(1); });
    checkReset(QStringLiteral("poi linguetta Parametric"), 0, true, false, [&] { modeTab(0); });
    if (loadRecord(kParam))
        checkReset(QStringLiteral("record parametrico, riclic su Parametric"), 0, true, true, reclick);
    if (loadRecord(kRM))
        checkReset(QStringLiteral("record Ray Marching, riclic su Ray Marching"), 1, true, true, reclick);
    if (loadRecord(kCS))
        checkReset(QStringLiteral("record Cross Section, riclic (superficie di default del sotto-tab)"),
                   1, true, true, reclick);
    if (loadRecord(kCS))
        checkReset(QStringLiteral("record Cross Section, linguetta Parametric"), 0, true, false,
                   [&] { modeTab(0); });
    checkReset(QStringLiteral("poi linguetta Ray Marching (sotto-tab Cross Section)"), 1, true, false,
               [&] { modeTab(1); });
    if (loadRecord(kParam))
        checkReset(QStringLiteral("record parametrico, NEW"), 0, false, false, [&] { pressNew(); });
    if (loadRecord(kRM))
        checkReset(QStringLiteral("record Ray Marching, NEW"), 1, false, false, [&] { pressNew(); });

    // MEMORIE PER MODALITA': un riclic o un NEW restando in un modo non tocca
    // la memoria dell'altro. Prima il reset la riscriveva coi valori del modo
    // corrente: un riclic in Ray Marching dava al parametrico 400 di Steps, uno
    // in parametrico al Ray Marching 100 Ray Steps. Sotto-tab 3D: il Cross
    // Section impone i suoi 350 e nasconderebbe il difetto.
    modeTab(1);
    if (m_mw->crossSectionTab()) {
        m_discardOnPrompt = true;
        ui->subTabImplicit->setCurrentIndex(0);  wait(1500);
        m_discardOnPrompt = false;
    }
    const int rmSteps = m_mw->m_scene.steps;
    modeTab(0);
    const int paramSteps = m_mw->m_scene.steps;
    reclick();
    pressNew();
    modeTab(1);
    check(m_mw->m_scene.steps == rmSteps,
          QStringLiteral("riclic e NEW in Parametric, poi Ray Marching -> Ray Steps %1 (attesi %2)")
              .arg(m_mw->m_scene.steps).arg(rmSteps));
    reclick();
    pressNew();
    modeTab(0);
    check(m_mw->m_scene.steps == paramSteps,
          QStringLiteral("riclic e NEW in Ray Marching, poi Parametric -> Steps %1 (attesi %2)")
              .arg(m_mw->m_scene.steps).arg(paramSteps));

    // USCITA DALLA SCENA VUOTA con una Shape parametrica, poi la linguetta Ray
    // Marching: i radio del marcher accesi. Li accende e spegne solo il blocco
    // della scena vuota, che all'uscita guardava la modalita' di quel momento.
    pressNew();
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) {
        modeTab(1);
        check(ui->radioMarcherFast->isEnabled() && ui->radioMarcherPrecise->isEnabled(),
              QStringLiteral("NEW, Shape parametrica, linguetta Ray Marching -> radio del marcher accesi (Fast %1, Precise %2)")
                  .arg(onOff(ui->radioMarcherFast->isEnabled()), onOff(ui->radioMarcherPrecise->isEnabled())));
        modeTab(0);
    }
}

void ScenarioTest::runMasterRecordsScenarios()
{
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Master su tutti i record: dopo il load tutto acceso, tasto STOP =="));
    const QList<LibraryItem> records = m_mw->m_libraryManager.m_motions;
    const QString filter = m_only.section(QLatin1Char(':'), 1);
    int ok = 0;
    for (const LibraryItem &item : records) {
        if (item.name.isEmpty()) continue;
        if (!filter.isEmpty() && !item.filePath.contains(QRegularExpression(filter, QRegularExpression::CaseInsensitiveOption))) continue;
        for (int attempt = 0; attempt < 3; ++attempt) {
            m_watchdogFired = false;
            m_mw->applyMotionExample(item);
            wait(1500);
            if (!m_watchdogFired) break;
        }
        // Il testo del tasto COM'E' a schermo, senza ricalcolarlo: un modulo che
        // parte in differita dopo l'ultimo ricalcolo lo lascerebbe indietro.
        const QString shown = m_mw->m_btnStart ? m_mw->m_btnStart->text().toUpper() : QString();
        const MainWindow::MasterActivity a = m_mw->masterActivity();
        QStringList off;
        if (a.eqAvailable && !a.eqRunning)         off << QStringLiteral("equazioni");
        if (a.texAvailable && !a.texRunning)       off << QStringLiteral("texture");
        if (a.bgAvailable && !a.bgRunning)         off << QStringLiteral("sfondo");
        if (a.borderAvailable && !a.borderRunning) off << QStringLiteral("bordo");
        if (a.cameraAvailable && !a.cameraRunning) off << QStringLiteral("camera");
        if (a.audioAvailable && !a.audioRunning)   off << QStringLiteral("suono");
        const QString expected = (a.anyRunning() && a.allRunning()) ? QStringLiteral("STOP") : QStringLiteral("START");
        const QString rel = QDir(m_root).relativeFilePath(item.filePath);
        if (!off.isEmpty() || shown != expected) {
            check(false, QStringLiteral("%1 -> tasto %2, atteso %3%4").arg(rel, shown, expected,
                      off.isEmpty() ? QString() : QStringLiteral(" (spenti: ") + off.join(QStringLiteral(", ")) + QLatin1Char(')')));
        } else {
            ++ok;
        }
        if (m_mw->m_audioController) m_mw->m_audioController->stopAll();
    }
    check(ok > 0, QStringLiteral("record con tutti i moduli accesi dopo il load: %1 su %2").arg(ok).arg(records.size()));
}

void ScenarioTest::runRendererAllScenarios()
{
    Ui::MainWindow *ui = m_mw->ui;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Comandi del dock RENDERER dopo il load di ogni preset =="));
    const QString filter = m_only.section(QLatin1Char(':'), 1);
    const QRegularExpression filterRe(filter, QRegularExpression::CaseInsensitiveOption);
    const QStringList rels = presetsWhere([&](const LibraryItem &item, bool) {
        return filter.isEmpty() || item.filePath.contains(filterRe);
    });
    int ok = 0;
    for (const QString &rel : rels) {
        if (!(rel.startsWith(QLatin1String("records/")) ? loadRecord(rel) : loadSurface(rel))) continue;
        QStringList bad;
        if (m_mw->isSceneEmpty()) bad << QStringLiteral("scena vuota");
        if (m_mw->m_emptySceneGated || !ui->stepSlider->isEnabled())
            bad << QStringLiteral("gate della scena vuota acceso (Steps %1)").arg(onOff(ui->stepSlider->isEnabled()));
        bad << surfaceControlsProblems();
        if (bad.isEmpty()) ++ok;
        else check(false, QStringLiteral("%1 -> %2").arg(rel, bad.join(QStringLiteral("; "))));
    }
    check(ok == rels.size(), QStringLiteral("preset coi comandi del dock RENDERER a posto dopo il load: %1 su %2")
                                 .arg(ok).arg(rels.size()));
}

void ScenarioTest::runLibraryRenameScenarios()
{
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Library: Rename (in una cartella temporanea) =="));

    QTemporaryDir tmp;
    if (!tmp.isValid()) {
        check(false, QStringLiteral("cartella temporanea non creata"));
        return;
    }
    const QString root = tmp.path();
    auto touch = [](const QString &path) {
        QFile f(path);
        if (f.open(QIODevice::WriteOnly)) f.write("{}");
    };
    QDir().mkpath(root + QStringLiteral("/Paths"));
    touch(root + QStringLiteral("/Paths/a.json"));
    touch(root + QStringLiteral("/Paths/x.json"));

    QString error;
    QString got = m_mw->renameLibraryPath(root + QStringLiteral("/Paths/a.json"), QStringLiteral("b"), &error);
    check(got == root + QStringLiteral("/Paths/b.json") && QFile::exists(got)
              && !QFile::exists(root + QStringLiteral("/Paths/a.json")),
          QStringLiteral("file rinominato (l'estensione resta)"));

    got = m_mw->renameLibraryPath(root + QStringLiteral("/Paths/b.json"), QStringLiteral("c.d"), &error);
    check(got.isEmpty() && !error.isEmpty() && QFile::exists(root + QStringLiteral("/Paths/b.json")),
          QStringLiteral("nome col punto -> rifiutato col motivo, file intatto"));

    got = m_mw->renameLibraryPath(root + QStringLiteral("/Paths/b.json"), QStringLiteral("x"), &error);
    check(got.isEmpty() && !error.isEmpty() && QFile::exists(root + QStringLiteral("/Paths/b.json")),
          QStringLiteral("nome gia' usato nella cartella -> rifiutato"));

    got = m_mw->renameLibraryPath(root + QStringLiteral("/Paths/b.json"), QStringLiteral("B"), &error);
    check(got == root + QStringLiteral("/Paths/B.json") && QDir(root + QStringLiteral("/Paths")).entryList().contains(QStringLiteral("B.json")),
          QStringLiteral("cambiano solo le maiuscole -> permesso"));

    // Cartella: il record in scena e gli appunti di Copia che stanno dentro la
    // seguono.
    const QString keepRecord = m_mw->m_currentRecordPath;
    const QStringList keepCut = m_mw->m_cutFilePaths;
    m_mw->m_currentRecordPath = root + QStringLiteral("/Paths/B.json");
    m_mw->m_cutFilePaths = { root + QStringLiteral("/Paths") };
    got = m_mw->renameLibraryPath(root + QStringLiteral("/Paths"), QStringLiteral("Routes"), &error);
    check(got == root + QStringLiteral("/Routes") && QFile::exists(root + QStringLiteral("/Routes/B.json")),
          QStringLiteral("cartella rinominata col suo contenuto"));
    check(m_mw->m_currentRecordPath == root + QStringLiteral("/Routes/B.json")
              && m_mw->m_cutFilePaths == QStringList{ root + QStringLiteral("/Routes") },
          QStringLiteral("cartella rinominata -> record in scena e appunti di Copia la seguono (%1, %2)")
              .arg(m_mw->m_currentRecordPath, m_mw->m_cutFilePaths.join(QStringLiteral(", "))));
    m_mw->m_currentRecordPath = keepRecord;
    m_mw->m_cutFilePaths = keepCut;
}

void ScenarioTest::runLibraryNameClashScenarios()
{
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Library: cartella e file con lo stesso nome =="));

    // 1. Senza disco, quindi senza dipendere dall'ordine: nell'albero c'e' gia'
    //    la voce di una texture col nome della cartella che si cerca.
    {
        LibraryManager lm;
        QTreeWidget tree;
        auto *fileItem = new QTreeWidgetItem();
        fileItem->setText(0, QStringLiteral("Shadertoy Style"));
        fileItem->setData(0, Qt::UserRole + 1, 0);
        tree.addTopLevelItem(fileItem);
        QTreeWidgetItem *folder = lm.getOrCreateSubCategory(&tree, nullptr, QStringLiteral("Shadertoy Style"));
        check(folder && folder != fileItem && tree.topLevelItemCount() == 2,
              QStringLiteral("texture gia' nell'albero col nome della cartella -> la cartella e' una voce nuova"));
        check(lm.getOrCreateSubCategory(&tree, nullptr, QStringLiteral("Shadertoy Style")) == folder,
              QStringLiteral("la ricerca successiva ritrova la cartella, non la texture"));
    }

    // 2. Dal disco, con loadFromDirectory come all'avvio. L'ordine in cui il
    //    disco restituisce file e cartella non si sceglie: con piu' coppie
    //    qualcuna capita col file PRIMA della cartella, il caso che si rompeva.
    QTemporaryDir tmp;
    if (!tmp.isValid()) {
        check(false, QStringLiteral("cartella temporanea non creata"));
        return;
    }
    const QString root = tmp.path() + QStringLiteral("/textures");
    const int pairs = 12;
    auto writeTexture = [](const QString &path, const QString &name) {
        QFile f(path);
        if (f.open(QIODevice::WriteOnly))
            f.write(QStringLiteral("{\"type\": \"custom_texture\", \"name\": \"%1\", \"code\": \"return vec3(1.0);\"}")
                        .arg(name).toUtf8());
    };
    for (int i = 0; i < pairs; ++i) {
        const QString name = QStringLiteral("Clash %1").arg(i);
        QDir().mkpath(root + QLatin1Char('/') + name);
        writeTexture(root + QLatin1Char('/') + name + QStringLiteral(".json"), name);
        writeTexture(root + QLatin1Char('/') + name + QStringLiteral("/Inner %1.json").arg(i),
                     QStringLiteral("Inner %1").arg(i));
    }
    int fileFirst = 0;
    {
        QStringList order;
        QDirIterator it(root, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
        while (it.hasNext()) order << QFileInfo(it.next()).fileName();
        for (int i = 0; i < pairs; ++i) {
            const QString name = QStringLiteral("Clash %1").arg(i);
            if (order.indexOf(name + QStringLiteral(".json")) < order.indexOf(name)) ++fileFirst;
        }
    }

    LibraryManager lm;
    QTreeWidget tree;
    lm.loadFromDirectory(root, &tree, LibraryType::Texture);
    int good = 0;
    QStringList bad;
    for (int i = 0; i < pairs; ++i) {
        const QString name = QStringLiteral("Clash %1").arg(i);
        QTreeWidgetItem *file = nullptr;
        QTreeWidgetItem *folder = nullptr;
        for (int k = 0; k < tree.topLevelItemCount(); ++k) {
            QTreeWidgetItem *it = tree.topLevelItem(k);
            if (it->text(0) != name) continue;
            if (it->data(0, Qt::UserRole + 1).isValid()) file = it;
            else folder = it;
        }
        const bool fileOk = file && !file->data(0, Qt::UserRole + 10).isValid() && file->childCount() == 0;
        const bool folderOk = folder
            && QDir::cleanPath(folder->data(0, Qt::UserRole + 10).toString())
                   == QDir::cleanPath(root + QLatin1Char('/') + name)
            && folder->childCount() == 1
            && folder->child(0)->text(0) == QStringLiteral("Inner %1").arg(i)
            && folder->child(0)->data(0, Qt::UserRole + 1).isValid();
        if (fileOk && folderOk) ++good;
        else bad << QStringLiteral("%1 (%2%3)").arg(name, fileOk ? QString() : QStringLiteral("file fuso o mancante "),
                                                     folderOk ? QString() : QStringLiteral("cartella senza voce propria"));
    }
    check(good == pairs,
          QStringLiteral("cartelle e texture omonime dal disco: %1 su %2 a posto (%3 lette col file prima della cartella)%4")
              .arg(good).arg(pairs).arg(fileFirst)
              .arg(bad.isEmpty() ? QString() : QStringLiteral(": ") + bad.join(QStringLiteral(", "))));
}

void ScenarioTest::runLibraryPasteScenarios()
{
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Library: copia e incolla di una cartella (in una cartella temporanea) =="));

    QTemporaryDir tmp;
    if (!tmp.isValid()) {
        check(false, QStringLiteral("cartella temporanea non creata"));
        return;
    }
    const QString root = tmp.path();
    auto touch = [](const QString &path) {
        QFile f(path);
        if (f.open(QIODevice::WriteOnly)) f.write("{}");
    };
    QDir().mkpath(root + QStringLiteral("/Paths/sub"));
    QDir().mkpath(root + QStringLiteral("/Paths2"));
    touch(root + QStringLiteral("/Paths/a.json"));
    touch(root + QStringLiteral("/Paths/sub/b.json"));

    // Come il menu: Copy riempie la lista, Paste la incolla nella destinazione.
    auto copyPaste = [&](const QString &src, const QString &dest) {
        m_mw->m_cutFilePaths = { src };
        m_mw->m_isCopyOperation = true;
        m_mw->m_fileOps->performPasteExample(dest);
        wait(300);
    };

    copyPaste(root + QStringLiteral("/Paths"), root);
    check(QFile::exists(root + QStringLiteral("/Paths_copy1/a.json"))
              && QFile::exists(root + QStringLiteral("/Paths_copy1/sub/b.json")),
          QStringLiteral("cartella incollata accanto a se stessa -> Paths_copy1 col suo contenuto"));

    copyPaste(root + QStringLiteral("/Paths"), root + QStringLiteral("/Paths2"));
    check(QFile::exists(root + QStringLiteral("/Paths2/Paths/sub/b.json")),
          QStringLiteral("incollata in Paths2 (nome con lo stesso prefisso) -> copiata"));

    copyPaste(root + QStringLiteral("/Paths"), root + QStringLiteral("/Paths/sub"));
    check(!QDir(root + QStringLiteral("/Paths/sub/Paths")).exists(),
          QStringLiteral("incollata in una sua sottocartella -> rifiutata"));

    // SPOSTAMENTO di una cartella che non si riesce a fare: l'originale resta
    // INTERO. Prima si copiava quel che si poteva e poi si cancellava comunque.
    auto put = [](const QString &path, const QByteArray &text) {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile f(path);
        if (f.open(QIODevice::WriteOnly)) f.write(text);
    };
    auto text = [](const QString &path) {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("assente");
    };
    put(root + QStringLiteral("/Move/Set/a.json"), "nuovo");
    put(root + QStringLiteral("/Move/Set/only.json"), "solo qui");
    put(root + QStringLiteral("/Dest/Set/a.json"), "vecchio");
    m_mw->m_cutFilePaths = { root + QStringLiteral("/Move/Set") };
    m_mw->m_isCopyOperation = false;
    m_mw->m_fileOps->performPasteExample(root + QStringLiteral("/Dest"));
    wait(300);
    check(text(root + QStringLiteral("/Move/Set/a.json")) == "nuovo"
              && text(root + QStringLiteral("/Move/Set/only.json")) == "solo qui"
              && text(root + QStringLiteral("/Dest/Set/a.json")) == "vecchio",
          QStringLiteral("cartella spostata dove ce n'e' una omonima -> nessuna delle due perde file"));

    // Il disco rifiuta la rinomina (la cartella madre e' di sola lettura) e un
    // file non si legge: la copia non riesce, e non ne resta un pezzo.
    const QString locked = root + QStringLiteral("/Move/Set/only.json");
    const auto noRead = QFile::WriteOwner;
    const auto rw = QFile::ReadOwner | QFile::WriteOwner;
    QFile::setPermissions(locked, noRead);
    QFile::setPermissions(root + QStringLiteral("/Move"), QFile::ReadOwner | QFile::ExeOwner);
    const bool moved = LibraryFileOperations::movePath(root + QStringLiteral("/Move/Set"),
                                                       root + QStringLiteral("/Dest/Set2"));
    QFile::setPermissions(root + QStringLiteral("/Move"), rw | QFile::ExeOwner);
    QFile::setPermissions(locked, rw);
    check(!moved && text(root + QStringLiteral("/Move/Set/a.json")) == "nuovo" && text(locked) == "solo qui"
              && !QFileInfo::exists(root + QStringLiteral("/Dest/Set2")),
          QStringLiteral("copia incompleta -> originale intatto, niente a meta' a destinazione"));

    // Rinomina rifiutata ma copia riuscita: arriva tutto, file nascosti compresi.
    put(root + QStringLiteral("/Move/Set/sub/.hidden"), "nascosto");
    QFile::setPermissions(root + QStringLiteral("/Move"), QFile::ReadOwner | QFile::ExeOwner);
    const bool moved2 = LibraryFileOperations::movePath(root + QStringLiteral("/Move/Set"),
                                                        root + QStringLiteral("/Dest/Set2"));
    QFile::setPermissions(root + QStringLiteral("/Move"), rw | QFile::ExeOwner);
    check(moved2 && text(root + QStringLiteral("/Dest/Set2/a.json")) == "nuovo"
              && text(root + QStringLiteral("/Dest/Set2/sub/.hidden")) == "nascosto"
              && !QFileInfo::exists(locked),
          QStringLiteral("rinomina rifiutata -> copiata tutta, poi tolta dal vecchio posto"));
    m_mw->m_cutFilePaths.clear();

    // SPOSTAMENTO (Taglia e Incolla) del preset in scena: il percorso ricordato
    // lo segue, o un Save successivo lo riscriverebbe nel posto vecchio.
    const QString savedRecordPath = m_mw->m_currentRecordPath;
    m_mw->m_currentRecordPath = root + QStringLiteral("/Paths/a.json");
    m_mw->m_cutFilePaths = { root + QStringLiteral("/Paths/a.json") };
    m_mw->m_isCopyOperation = false;
    m_mw->m_fileOps->performPasteExample(root + QStringLiteral("/Paths2"));
    wait(300);
    check(QFile::exists(root + QStringLiteral("/Paths2/a.json"))
              && m_mw->m_currentRecordPath == root + QStringLiteral("/Paths2/a.json"),
          QStringLiteral("preset in scena spostato -> il percorso ricordato lo segue (%1)")
              .arg(QDir(root).relativeFilePath(m_mw->m_currentRecordPath)));
    m_mw->m_currentRecordPath = savedRecordPath;

    m_mw->m_cutFilePaths.clear();

    // L'INCOLLA DA TASTIERA, senza cartella esplicita: accanto alla voce
    // selezionata, o nella radice del ramo del file per POSIZIONE. Si guarda
    // solo la destinazione: i percorsi non devono esistere e la libreria non si
    // tocca. Prima il ramo si indovinava cercando "record", "motion", "sound"
    // nel percorso, e accanto a un suono non si incollava.
    Ui::MainWindow *ui = m_mw->ui;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Library: dove va l'Incolla da tastiera =="));
    const QString shapes = LibraryFolders::branchDir(LibraryFolders::Branch::Surfaces);
    const QString records = LibraryFolders::branchDir(LibraryFolders::Branch::Records);
    const QString textures = LibraryFolders::branchDir(LibraryFolders::Branch::Textures);
    ui->tabWidget->setCurrentWidget(ui->Surface);
    ui->treeSurfaces->clearSelection();
    wait(100);
    auto destOf = [this](const QString &copied) {
        m_mw->m_cutFilePaths = { copied };
        const QString dest = m_mw->m_fileOps->pasteDestination();
        m_mw->m_cutFilePaths.clear();
        return dest;
    };
    QString dest = destOf(shapes + QStringLiteral("/Sound Records/a.json"));
    check(dest == shapes, QStringLiteral("Shape in una cartella col nome di un altro ramo -> radice delle Shapes (%1)").arg(dest));
    dest = destOf(records + QStringLiteral("/Sounds/a.json"));
    check(dest == records, QStringLiteral("Record in una cartella Sounds -> radice dei Record (%1)").arg(dest));
    dest = destOf(textures + QStringLiteral("/Images"));
    check(dest == textures, QStringLiteral("cartella delle Texture -> radice delle Texture (%1)").arg(dest));

    QTreeWidgetItem *sound = nullptr;
    for (QTreeWidgetItemIterator it(ui->treeSounds); *it && !sound; ++it)
        if ((*it)->parent() && (*it)->data(0, Qt::UserRole + 3).isValid()) sound = *it;
    check(sound != nullptr, QStringLiteral("un suono dentro una cartella della Library"));
    if (sound) {
        const QString soundDir = QFileInfo(m_mw->m_libraryManager.getSound(sound->data(0, Qt::UserRole + 3).toInt()).filePath).absolutePath();
        QWidget *soundsTab = nullptr;
        for (int i = 0; i < ui->tabWidget->count() && !soundsTab; ++i)
            if (ui->tabWidget->widget(i)->isAncestorOf(ui->treeSounds)) soundsTab = ui->tabWidget->widget(i);
        ui->tabWidget->setCurrentWidget(soundsTab);
        ui->treeSounds->setCurrentItem(sound);
        wait(100);
        dest = destOf(shapes + QStringLiteral("/a.json"));
        check(dest == soundDir, QStringLiteral("con un suono selezionato -> accanto al suono (%1)").arg(dest));
        ui->treeSounds->clearSelection();
        ui->tabWidget->setCurrentWidget(ui->Surface);
    }
}

void ScenarioTest::runLibraryFolderScenarios()
{
    // Il ripristino di fabbrica non cancella prima di aver scritto (2026-12-24, da
    // Windows su una cartella condivisa: 102 preset spariti dalla libreria).
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Preset di fabbrica =="));
    {
        QTemporaryDir tmp;
        const QString src = QStringLiteral(":/library/presets/textures");
        const QString dst = tmp.path() + QStringLiteral("/textures");
        const auto files = [](const QString &dir) {
            QStringList l;
            QDirIterator it(dir, QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext()) l << it.next().mid(dir.size());
            l.sort();
            return l;
        };
        const auto bytes = [](const QString &path) {
            QFile f(path);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        };
        const int failedNew = LibraryFolders::syncResources(src, dst);
        const QStringList all = files(src);
        check(failedNew == 0 && !all.isEmpty() && files(dst) == all,
              QStringLiteral("preset di fabbrica in una cartella vuota: %1 file, nessun residuo (%2 scritti)")
                  .arg(all.size()).arg(files(dst).size()));
        const QString one = all.value(0);
        const auto spoil = [&]() {
            QFile::setPermissions(dst + one, QFile::ReadOwner | QFile::WriteOwner);
            QFile f(dst + one);
            return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write("mio") == 3;
        };
        int yesToAll = 1;
        const bool spoiled = spoil();
        const int failedBack = LibraryFolders::syncResources(src, dst, true, &yesToAll);
        check(spoiled && failedBack == 0 && bytes(dst + one) == bytes(src + one) && files(dst) == all,
              QStringLiteral("ripristino di un preset modificato: torna quello di fabbrica (%1)").arg(one));
#if defined(Q_OS_MACOS) || defined(Q_OS_LINUX)
        // Una cartella dove non si crea ne' si cancella (come la condivisa di
        // Windows, dove il file provvisorio non prendeva il nome): il vecchio
        // modo lasciava il file mancante o vecchio, ora si scrive lo stesso.
        const QString dir = QFileInfo(dst + one).absolutePath();
        const bool spoiledAgain = spoil();
        QFile::setPermissions(dir, QFile::ReadOwner | QFile::ExeOwner);
        const int failedLocked = LibraryFolders::syncResources(src, dst, true, &yesToAll);
        QFile::setPermissions(dir, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        check(spoiledAgain && failedLocked == 0 && bytes(dst + one) == bytes(src + one) && files(dst) == all,
              QStringLiteral("e anche dove non si possono creare file accanto (%1 non scritti)").arg(failedLocked));
#endif

        // UN PRESET DI FABBRICA TOLTO NON TORNA ALL'AVVIO (2026-12-25: cancellato
        // o rinominato, ricompariva alla riapertura). La radice della libreria e'
        // per un momento la cartella di prova; l'avvio e' syncResources senza ripristino.
        {
            QSettings settings;
            const QString rootKey = QStringLiteral("libraryRootPath");
            struct RootGuard {
                QString key; QVariant was;
                ~RootGuard() { QSettings().setValue(key, was); }
            } rootGuard{ rootKey, settings.value(rootKey) };
            settings.setValue(rootKey, tmp.path());
            const auto markers = [&]() { return files(dst).filter(QRegularExpression(QStringLiteral("\\.deleted$"))); };
            QString inFolder;   // un preset dentro una sottocartella
            for (const QString &f : all) if (f.count(QLatin1Char('/')) >= 2) { inFolder = f; break; }
            const QString folder = inFolder.left(inFolder.indexOf(QLatin1Char('/'), 1));

            // Cestino, e Undo.
            DeletionBackup backup;
            backup.originalPath = dst + inFolder;
            backup.isValid = LibraryManager::moveToTrash(dst + inFolder, false, &backup.backupPath);
            LibraryFolders::syncResources(src, dst);
            const bool stays = backup.isValid && !QFile::exists(dst + inFolder);
            LibraryManager undo;
            const bool undone = undo.restore(backup);
            check(stays && undone && files(dst) == all,
                  QStringLiteral("preset di fabbrica nel Cestino: all'avvio non torna (%1), con Undo si' e senza segnaposto (%2)")
                      .arg(inFolder, markers().join(QStringLiteral(", "))));

            // Una cartella intera rinominata: ne' ricreata ne' doppia; e ritorno.
            QString error;
            const QString renamed = m_mw->renameLibraryPath(dst + folder, QStringLiteral("Mia cartella"), &error);
            LibraryFolders::syncResources(src, dst);
            const bool onlyNew = !renamed.isEmpty() && !QFileInfo::exists(dst + folder) && files(dst).size() == all.size() + 1;
            const QString back = m_mw->renameLibraryPath(renamed, folder.mid(1), &error);
            check(onlyNew && !back.isEmpty() && files(dst) == all,
                  QStringLiteral("cartella di fabbrica rinominata: all'avvio la vecchia non torna, nemmeno vuota (%1); "
                                 "col nome di prima niente segnaposti").arg(folder));

            // Spostato altrove (taglia e incolla, trascinamento). Un file mio non lascia segnaposti.
            const QString moved = dst + QStringLiteral("/mosso.json");
            const QString mine2 = dst + QStringLiteral("/mio.json");
            const bool ok = LibraryFileOperations::movePath(dst + inFolder, moved)
                            && LibraryFileOperations::movePath(moved, mine2);
            LibraryFolders::syncResources(src, dst);
            check(ok && !QFile::exists(dst + inFolder) && markers() == QStringList(inFolder + QStringLiteral(".deleted")),
                  QStringLiteral("preset di fabbrica spostato: all'avvio non torna; segnaposti: %1").arg(markers().join(QStringLiteral(", "))));
            QFile::remove(mine2);

            // Restore Factory Presets rimette tutto, anche una cartella tolta.
            QDir(dst + folder).removeRecursively();
            LibraryFolders::markRemoved(dst + folder);
            LibraryFolders::syncResources(src, dst);
            const bool folderStays = !QFileInfo::exists(dst + folder);
            const int failedAll = LibraryFolders::syncResources(src, dst, true, &yesToAll);
            check(folderStays && failedAll == 0 && files(dst) == all,
                  QStringLiteral("cartella tolta: non torna all'avvio, torna intera col ripristino, senza segnaposti (%1 file su %2)")
                      .arg(files(dst).size()).arg(all.size()));
        }
    }

    Ui::MainWindow *ui = m_mw->ui;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Library: aprire e chiudere una cartella non sposta il focus =="));

    // Clic VERI sul viewport: la selezione la fa Qt al press, come per l'utente,
    // quindi l'albero dev'essere a schermo.
    ui->dockSurfaces->show();
    ui->dockSurfaces->raise();
    ui->tabWidget->setCurrentWidget(ui->Surface);
    wait(300);

    QTreeWidget *tree = ui->treeSurfaces;
    QTreeWidgetItem *leaf = nullptr;
    for (QTreeWidgetItemIterator it(tree); *it && !leaf; ++it)
        if ((*it)->childCount() == 0 && (*it)->parent() && (*it)->data(0, Qt::UserRole).isValid())
            leaf = *it;
    if (!leaf) {
        check(false, QStringLiteral("nessun preset dentro una cartella delle Surfaces"));
        return;
    }
    QTreeWidgetItem *folder = leaf->parent();
    for (QTreeWidgetItem *p = folder; p; p = p->parent()) p->setExpanded(true);

    // Il preset caricato col click, come fa l'utente.
    m_discardOnPrompt = true;
    tree->setCurrentItem(leaf);
    emit tree->itemClicked(leaf, 0);
    wait(1200);
    m_discardOnPrompt = false;
    tree->scrollToItem(folder);
    wait(200);

    // Una texture evidenziata in un ALTRO albero: il clic su una cartella delle
    // Surfaces non deve togliergliela.
    QTreeWidgetItem *tex = nullptr;
    for (QTreeWidgetItemIterator it(ui->treeTextures); *it && !tex; ++it)
        if ((*it)->childCount() == 0 && (*it)->data(0, Qt::UserRole + 1).isValid()) tex = *it;
    if (tex) ui->treeTextures->setCurrentItem(tex);

    const QString name = leaf->text(0);
    auto focusOk = [&](const QString &step) {
        QStringList bad;
        if (!leaf->isSelected()) bad << QStringLiteral("il preset non e' evidenziato");
        if (folder->isSelected()) bad << QStringLiteral("la cartella e' selezionata");
        if (tree->currentItem() != leaf) bad << QStringLiteral("l'elemento corrente non e' il preset");
        if (tex && !tex->isSelected()) bad << QStringLiteral("la texture ha perso l'evidenziazione");
        check(bad.isEmpty(), QStringLiteral("%1 -> focus su '%2'%3").arg(step, name,
                  bad.isEmpty() ? QString() : QStringLiteral(": ") + bad.join(QStringLiteral("; "))));
    };
    auto mouse = [&](QEvent::Type type, QTreeWidgetItem *it) {
        const QPoint pos = tree->visualItemRect(it).center();
        QMouseEvent e(type, pos, tree->viewport()->mapToGlobal(pos), Qt::LeftButton,
                      type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                      Qt::NoModifier);
        QCoreApplication::sendEvent(tree->viewport(), &e);
    };
    auto doubleClick = [&](QTreeWidgetItem *it) {
        mouse(QEvent::MouseButtonPress, it);
        mouse(QEvent::MouseButtonRelease, it);
        mouse(QEvent::MouseButtonDblClick, it);
        mouse(QEvent::MouseButtonRelease, it);
        wait(300);
    };

    focusOk(QStringLiteral("preset caricato"));

    // IL DITO CHE SCORRE SULL'ELENCO (iPhone e iPad: alberi senza trascinamento,
    // selezione singola, initTree). Prima la selezione seguiva il dito voce
    // dopo voce e il rilascio su un'altra voce non caricava: l'evidenziato non
    // era piu' il preset a schermo. Ora il dito che si allontana oltre la
    // soglia del trascinamento non sposta niente e non carica; il tap resta.
    {
        QTreeWidgetItem *other = nullptr;
        for (int i = 0; i < folder->childCount() && !other; ++i)
            if (folder->child(i) != leaf && folder->child(i)->childCount() == 0) other = folder->child(i);
        if (!other) {
            check(false, QStringLiteral("dito che scorre: serve un secondo preset nella cartella di '%1'").arg(name));
        } else {
            const auto dragMode = tree->dragDropMode();
            const auto selMode = tree->selectionMode();
            tree->setDragDropMode(QAbstractItemView::NoDragDrop);
            tree->setSelectionMode(QAbstractItemView::SingleSelection);
            tree->scrollToItem(other);
            wait(200);
            int clicks = 0;
            const auto conn = QObject::connect(tree, &QTreeWidget::itemClicked, tree, [&clicks]() { ++clicks; });
            auto moveTo = [&](const QPoint &pos) {
                QMouseEvent move(QEvent::MouseMove, pos, tree->viewport()->mapToGlobal(pos), Qt::NoButton,
                                 Qt::LeftButton, Qt::NoModifier);
                QCoreApplication::sendEvent(tree->viewport(), &move);
            };
            const QPoint start = tree->visualItemRect(other).center();
            const int step = std::max(QApplication::startDragDistance(), 4);
            // Giu' di qualche voce e di nuovo sulla voce premuta, poi il rilascio:
            // Qt emetteva itemClicked (stessa voce alla pressione e al rilascio).
            mouse(QEvent::MouseButtonPress, other);
            const bool pressSelects = other->isSelected();
            for (int k = 1; k <= 4; ++k) moveTo(start + QPoint(0, k * step * 2));
            const bool backAtPress = leaf->isSelected() && !other->isSelected() && tree->currentItem() == leaf;
            for (int k = 3; k >= 0; --k) moveTo(start + QPoint(0, k * step * 2));
            mouse(QEvent::MouseButtonRelease, other);
            wait(300);
            check(pressSelects && backAtPress && clicks == 0,
                  QStringLiteral("dito che scorre da '%1' e ci torna: alla pressione la voce si evidenzia (%2), appena il "
                                 "dito si muove l'evidenziazione torna sul preset a schermo (%3), il rilascio non carica "
                                 "(%4 clic)").arg(other->text(0)).arg(pressSelects).arg(backAtPress).arg(clicks));
            focusOk(QStringLiteral("dito che scorre e torna sulla voce premuta"));
            // Il dito che si ferma su un'altra voce: niente.
            mouse(QEvent::MouseButtonPress, other);
            for (int k = 1; k <= 6; ++k) moveTo(start + QPoint(0, -k * step * 2));
            {
                const QPoint end = start + QPoint(0, -12 * step);
                QMouseEvent release(QEvent::MouseButtonRelease, end, tree->viewport()->mapToGlobal(end), Qt::LeftButton,
                                    Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(tree->viewport(), &release);
            }
            wait(300);
            check(clicks == 0, QStringLiteral("dito che scorre e si ferma su un'altra voce: nessun load (%1 clic)").arg(clicks));
            focusOk(QStringLiteral("dito che scorre e si ferma altrove"));
            // Il tap carica, come sempre.
            m_discardOnPrompt = true;
            mouse(QEvent::MouseButtonPress, other);
            mouse(QEvent::MouseButtonRelease, other);
            wait(1200);
            check(clicks == 1 && other->isSelected() && tree->currentItem() == other,
                  QStringLiteral("tap su '%1': carica e lo evidenzia (%2 clic)").arg(other->text(0)).arg(clicks));
            QObject::disconnect(conn);
            // Di nuovo il preset di prima, e l'albero com'era.
            tree->setCurrentItem(leaf);
            emit tree->itemClicked(leaf, 0);
            wait(1200);
            m_discardOnPrompt = false;
            tree->setDragDropMode(dragMode);
            tree->setSelectionMode(selMode);
            tree->scrollToItem(folder);
            // I load hanno riallineato l'albero delle texture: la texture
            // evidenziata del test torna com'era (vedi sopra).
            if (tex) ui->treeTextures->setCurrentItem(tex);
            wait(200);
            focusOk(QStringLiteral("di nuovo il preset di prima, albero come sul desktop"));
        }
    }

    doubleClick(folder);
    check(!folder->isExpanded(), QStringLiteral("doppio clic sulla cartella -> si chiude"));
    focusOk(QStringLiteral("cartella chiusa col doppio clic"));
    doubleClick(folder);
    check(folder->isExpanded(), QStringLiteral("doppio clic sulla cartella -> si riapre"));
    focusOk(QStringLiteral("cartella riaperta col doppio clic"));

    // Clic singolo: la cartella non prende il focus nemmeno alla pressione
    // (prima lo prendeva e lo teneva; poi lo prendeva e lo rendeva al rilascio,
    // un lampo), e gli altri alberi non perdono la loro evidenziazione.
    mouse(QEvent::MouseButtonPress, folder);
    focusOk(QStringLiteral("pressione sulla cartella, prima del rilascio"));
    {
        // Un clic che trema di un pixel non e' un trascinamento.
        const QPoint pos = tree->visualItemRect(folder).center() + QPoint(1, 0);
        QMouseEvent move(QEvent::MouseMove, pos, tree->viewport()->mapToGlobal(pos), Qt::NoButton,
                         Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(tree->viewport(), &move);
    }
    mouse(QEvent::MouseButtonRelease, folder);
    wait(300);
    focusOk(QStringLiteral("clic singolo sulla cartella"));
    check(!tex || tex->isSelected(),
          QStringLiteral("clic singolo su una cartella delle Surfaces -> la texture resta evidenziata"));
    // Cmd/Ctrl+clic: selezione multipla voluta, preset e cartella insieme.
    {
        const QPoint pos = tree->visualItemRect(folder).center();
        QMouseEvent press(QEvent::MouseButtonPress, pos, tree->viewport()->mapToGlobal(pos), Qt::LeftButton,
                          Qt::LeftButton, Qt::ControlModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, pos, tree->viewport()->mapToGlobal(pos), Qt::LeftButton,
                            Qt::NoButton, Qt::ControlModifier);
        QCoreApplication::sendEvent(tree->viewport(), &press);
        QCoreApplication::sendEvent(tree->viewport(), &release);
        wait(300);
        check(folder->isSelected() && !leaf->isSelected() && tree->currentItem() == leaf,
              QStringLiteral("Cmd+clic sulla cartella -> selezionata la cartella; il preset a schermo esce dalla "
                             "selezione e resta corrente (grigio)"));
        tree->selectionModel()->clearSelection();
        tree->setCurrentItem(leaf);
        wait(200);
    }
    // Cmd/Ctrl+clic e Shift+clic su un ALTRO PRESET: selezione multipla, non
    // un load (prima il preset si caricava subito); il clic semplice lo carica.
    {
        QTreeWidgetItem *second = nullptr;
        for (int i = 0; i < folder->childCount() && !second; ++i)
            if (folder->child(i) != leaf && folder->child(i)->childCount() == 0) second = folder->child(i);
        if (second) {
            auto click = [&](Qt::KeyboardModifiers mods, Qt::KeyboardModifiers releaseMods) {
                const QPoint pos = tree->visualItemRect(second).center();
                const QPoint global = tree->viewport()->mapToGlobal(pos);
                QMouseEvent press(QEvent::MouseButtonPress, pos, global, Qt::LeftButton, Qt::LeftButton, mods);
                QMouseEvent release(QEvent::MouseButtonRelease, pos, global, Qt::LeftButton, Qt::NoButton, releaseMods);
                m_discardOnPrompt = true;
                QCoreApplication::sendEvent(tree->viewport(), &press);
                QCoreApplication::sendEvent(tree->viewport(), &release);
                wait(1200);
                m_discardOnPrompt = false;
            };
            // Cmd e Shift tenuti per tutto il clic, e Cmd lasciato prima del tasto.
            // Col Cmd il preset a schermo esce dalla selezione e resta grigio (un
            // Delete non lo deve prendere); lo Shift prende l'intervallo, lui compreso.
            const struct { Qt::KeyboardModifiers press, release; const char *name; bool range; } gestures[] = {
                { Qt::ControlModifier, Qt::ControlModifier, "Cmd", false },
                { Qt::ShiftModifier, Qt::ShiftModifier, "Shift", true },
                { Qt::ControlModifier, Qt::NoModifier, "Cmd (lasciato prima del tasto)", false },
            };
            for (const auto &g : gestures) {
                click(g.press, g.release);
                // Lo Shift parte dall'ultima voce premuta (qui il Cmd+clic di prima):
                // del preset a schermo si guarda solo che resti corrente.
                const bool selected = second->isSelected() && (g.range || !leaf->isSelected())
                                      && tree->currentItem() == leaf;
                check(selected && m_mw->m_lastLoadedLibraryItem == leaf,
                      QStringLiteral("%1+clic su un altro preset -> %2, il preset a schermo corrente, nessun load")
                          .arg(QString::fromLatin1(g.name),
                               g.range ? QStringLiteral("selezionato l'intervallo")
                                       : QStringLiteral("selezionato lui solo, il preset a schermo fuori dalla selezione")));
                tree->selectionModel()->clearSelection();
                tree->setCurrentItem(leaf);
                wait(200);
            }
            // Il clic che arriva con due preset selezionati: nessun load, qualunque
            // cosa dicano i modificatori (la selezione e' la prova che non sbaglia).
            {
                second->setSelected(true);
                m_discardOnPrompt = true;
                emit tree->itemClicked(second, 0);
                wait(1200);
                m_discardOnPrompt = false;
                check(m_mw->m_lastLoadedLibraryItem == leaf,
                      QStringLiteral("clic con due preset selezionati -> nessun load"));
                tree->selectionModel()->clearSelection();
                tree->setCurrentItem(leaf);
                wait(200);
            }
            click(Qt::NoModifier, Qt::NoModifier);
            check(m_mw->m_lastLoadedLibraryItem == second && second->isSelected() && !leaf->isSelected(),
                  QStringLiteral("clic semplice sull'altro preset -> caricato"));
            // Di nuovo il primo, per il resto della sezione, e la texture
            // evidenziata nell'altro albero (il load di una Shape la toglie).
            m_discardOnPrompt = true;
            tree->setCurrentItem(leaf);
            emit tree->itemClicked(leaf, 0);
            wait(1200);
            m_discardOnPrompt = false;
            if (tex) ui->treeTextures->setCurrentItem(tex);
        } else {
            check(false, QStringLiteral("la cartella del preset non ne ha un secondo"));
        }
    }

    // Tap su mobile: il press seleziona la cartella, poi onExampleItemClicked la
    // apre o la chiude (setExpanded). Qui il secondo passo e' simulato.
    folder->setExpanded(false);
    wait(200);
    focusOk(QStringLiteral("tap mobile simulato, cartella chiusa"));
    mouse(QEvent::MouseButtonPress, folder);
    mouse(QEvent::MouseButtonRelease, folder);
    folder->setExpanded(true);
    wait(200);
    focusOk(QStringLiteral("tap mobile simulato, cartella riaperta"));

    // Un'espansione del PROGRAMMA con un altro preset evidenziato non lo tocca.
    QTreeWidgetItem *other = nullptr;
    for (QTreeWidgetItemIterator it(tree); *it && !other; ++it)
        if ((*it)->childCount() == 0 && *it != leaf && (*it)->data(0, Qt::UserRole).isValid()) other = *it;
    if (other) {
        tree->setCurrentItem(other);
        folder->setExpanded(false);
        folder->setExpanded(true);
        wait(200);
        check(other->isSelected() && !leaf->isSelected(),
              QStringLiteral("espansione del programma con un altro preset evidenziato -> resta quello"));
    }

    // MENU CONTESTUALE: l'evidenziazione resta sul preset a schermo. Durante il
    // menu sta sulla voce cliccata (il bersaglio dei comandi), alla chiusura
    // torna com'era. Pressione e rilascio destri veri, poi il menu: l'ordine di
    // Windows, il piu' sfavorevole (il rilascio su un'area vuota svuota la
    // selezione; su macOS il menu si apre alla pressione e il rilascio va al
    // menu). Lo chiude un timer, perche' exec() blocca.
    if (!other) return;
    tree->setCurrentItem(leaf);
    wait(200);
    auto rightClick = [&](const QPoint &pos, const QString &actionPrefix) {
        const QPoint global = tree->viewport()->mapToGlobal(pos);
        QMouseEvent press(QEvent::MouseButtonPress, pos, global, Qt::RightButton, Qt::RightButton, Qt::NoModifier);
        QCoreApplication::sendEvent(tree->viewport(), &press);
        QMouseEvent release(QEvent::MouseButtonRelease, pos, global, Qt::RightButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(tree->viewport(), &release);
        // Stato condiviso: se il menu non si aprisse, il timer scatterebbe a
        // funzione gia' uscita.
        auto during = std::make_shared<QStringList>();
        QTimer::singleShot(300, this, [this, during, actionPrefix, tree] {
            auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            // Su macOS un menu si chiude da solo se l'app perde il primo piano
            // mentre il test gira: lo si dice, invece di leggere lo stato gia'
            // ripristinato come un errore del focus.
            if (!menu) { *during << QStringLiteral("menu non aperto (app non in primo piano?)"); return; }
            for (QTreeWidgetItem *i : tree->selectedItems()) *during << i->text(0);
            // L'elemento corrente durante il menu, in coda all'elenco, col grigio
            // dipinto come sfondo (quello di Fusion non c'e' senza fuoco).
            QTreeWidgetItem *cur = tree->currentItem();
            *during << QStringLiteral("corrente: %1%2").arg(cur ? cur->text(0) : QStringLiteral("-"),
                (cur && cur->background(0).style() != Qt::NoBrush) ? QStringLiteral(" (grigio)") : QString());
            tree->grab().save(m_outDir + QStringLiteral("/library-menu-%1.png").arg(actionPrefix.isEmpty() ? QStringLiteral("open") : actionPrefix));
            if (!actionPrefix.isEmpty())
                for (QAction *a : menu->actions())
                    if (a->text().startsWith(actionPrefix)) { a->trigger(); break; }
            menu->close();
        });
        emit tree->customContextMenuRequested(pos);   // torna a menu chiuso
        wait(300);
        return *during;
    };
    auto onScreenOk = [&](const QString &step, const QStringList &during, const QString &wantDuring) {
        QStringList bad;
        if (tree->selectedItems() != QList<QTreeWidgetItem *>{ leaf })
            bad << QStringLiteral("evidenziate %1 voci, il preset a schermo %2")
                       .arg(tree->selectedItems().size()).arg(leaf->isSelected() ? QStringLiteral("si'") : QStringLiteral("no"));
        if (tree->currentItem() != leaf) bad << QStringLiteral("l'elemento corrente non e' il preset a schermo");
        if (leaf->background(0).style() != Qt::NoBrush) bad << QStringLiteral("il grigio del menu e' rimasto");
        // Durante il menu: la voce cliccata selezionata (bersaglio dei comandi),
        // il preset a schermo corrente (grigio).
        QStringList want;
        if (!wantDuring.isEmpty()) want << wantDuring;
        want << QStringLiteral("corrente: %1 (grigio)").arg(name);
        if (during != want)
            bad << QStringLiteral("durante il menu [%1], atteso [%2]").arg(during.join(QStringLiteral(", ")), want.join(QStringLiteral(", ")));
        check(bad.isEmpty(), QStringLiteral("%1 -> a menu chiuso focus su '%2'%3").arg(step, name,
                  bad.isEmpty() ? QString() : QStringLiteral(": ") + bad.join(QStringLiteral("; "))));
    };
    tree->scrollToItem(other);
    wait(200);
    const QPoint otherPos = tree->visualItemRect(other).center();
    onScreenOk(QStringLiteral("tasto destro su un altro preset, menu chiuso"),
               rightClick(otherPos, QString()), other->text(0));
    onScreenOk(QStringLiteral("tasto destro su un altro preset, Copy"),
               rightClick(otherPos, QStringLiteral("Copy")), other->text(0));
    // SELEZIONE MULTIPLA E MENU: Cmd+clic su un altro preset (il grigio resta
    // sul preset a schermo), Copy dal menu; alla chiusura resta il solo preset
    // a schermo (prima restavano evidenziati tutti, col grigio sull'ultimo).
    {
        const QPoint global = tree->viewport()->mapToGlobal(otherPos);
        QMouseEvent press(QEvent::MouseButtonPress, otherPos, global, Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, otherPos, global, Qt::LeftButton, Qt::NoButton, Qt::ControlModifier);
        QCoreApplication::sendEvent(tree->viewport(), &press);
        QCoreApplication::sendEvent(tree->viewport(), &release);
        wait(200);
        check(!leaf->isSelected() && other->isSelected() && tree->currentItem() == leaf,
              QStringLiteral("Cmd+clic su un altro preset: selezionato lui, il preset a schermo fuori dalla "
                             "selezione e grigio"));
        const QStringList during = rightClick(otherPos, QStringLiteral("Copy"));
        check(tree->selectedItems() == QList<QTreeWidgetItem *>{ leaf } && tree->currentItem() == leaf
                  && during.contains(other->text(0)) && !during.contains(name)
                  && during.contains(QStringLiteral("corrente: %1 (grigio)").arg(name)),
              QStringLiteral("selezione col Cmd, Copy: durante il menu il bersaglio e' la sola voce scelta, il preset "
                             "a schermo grigio [%1]; a menu chiuso il solo preset a schermo (%2 voci evidenziate)")
                  .arg(during.join(QStringLiteral(", "))).arg(tree->selectedItems().size()));
    }
    // Area vuota: rami chiusi, cosi' sotto le cartelle c'e' spazio libero.
    tree->collapseAll();
    wait(200);
    const QPoint emptyPos(10, tree->viewport()->height() - 5);
    if (tree->itemAt(emptyPos)) {
        check(false, QStringLiteral("nessuna area vuota nell'albero delle Surfaces a rami chiusi"));
    } else {
        onScreenOk(QStringLiteral("tasto destro su un'area vuota"), rightClick(emptyPos, QString()), QString());
        // Clic SINISTRO sul vuoto con una selezione multipla: resta il solo
        // preset a schermo (prima si toglieva tutto, e il grigio restava dove
        // l'avevano lasciato l'ultimo Cmd+clic o un Incolla).
        other->setSelected(true);
        const QPoint global = tree->viewport()->mapToGlobal(emptyPos);
        QMouseEvent press(QEvent::MouseButtonPress, emptyPos, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, emptyPos, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(tree->viewport(), &press);
        QCoreApplication::sendEvent(tree->viewport(), &release);
        wait(200);
        check(tree->selectedItems() == QList<QTreeWidgetItem *>{ leaf } && tree->currentItem() == leaf,
              QStringLiteral("clic sinistro sul vuoto con due preset selezionati -> resta il solo preset a schermo "
                             "(%1 voci evidenziate)").arg(tree->selectedItems().size()));
    }
    for (QTreeWidgetItem *p = folder; p; p = p->parent()) p->setExpanded(true);

    // DOPO UNA RILETTURA DELLA LIBRERIA (refreshRepositories: la fa partire il
    // watcher della cartella, 500 ms dopo un Incolla, a menu gia' chiuso e
    // evidenziazione gia' rimessa) il preset a schermo resta l'elemento
    // corrente. Prima tornava la sola selezione: il primo Cmd+clic non lo
    // toglieva piu', e i comandi del menu agivano anche su di lui (segnalato
    // dall'utente: copia, incolla, Cmd+clic su tre voci -> quattro evidenziate).
    // Gli item si ricostruiscono: dopo, si ritrovano per percorso.
    {
        const QString leafPath = LibraryTreeFocus::itemPath(leaf);
        const QString otherPath = LibraryTreeFocus::itemPath(other);
        tree->clearSelection();
        leaf->setSelected(true);
        tree->setCurrentItem(leaf);
        m_mw->refreshRepositories();
        wait(200);
        QTreeWidgetItem *leafAfter = LibraryTreeFocus::itemAt(tree, leafPath);
        QTreeWidgetItem *otherAfter = LibraryTreeFocus::itemAt(tree, otherPath);
        check(leafAfter && tree->currentItem() == leafAfter
                  && tree->selectedItems() == QList<QTreeWidgetItem *>{ leafAfter },
              QStringLiteral("libreria riletta: il preset a schermo resta selezionato e corrente (corrente: %1)")
                  .arg(tree->currentItem() ? tree->currentItem()->text(0) : QStringLiteral("-")));
        if (leafAfter && otherAfter) {
            tree->scrollToItem(otherAfter);
            wait(200);
            const QPoint pos = tree->visualItemRect(otherAfter).center();
            const QPoint global = tree->viewport()->mapToGlobal(pos);
            QMouseEvent press(QEvent::MouseButtonPress, pos, global, Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
            QMouseEvent release(QEvent::MouseButtonRelease, pos, global, Qt::LeftButton, Qt::NoButton, Qt::ControlModifier);
            QCoreApplication::sendEvent(tree->viewport(), &press);
            QCoreApplication::sendEvent(tree->viewport(), &release);
            wait(200);
            check(!leafAfter->isSelected() && otherAfter->isSelected() && tree->currentItem() == leafAfter,
                  QStringLiteral("libreria riletta, poi Cmd+clic su un altro preset: selezionato lui solo, il preset "
                                 "a schermo fuori dalla selezione e grigio (%1 voci evidenziate)")
                      .arg(tree->selectedItems().size()));
            LibraryTreeFocus::restoreHighlight(tree, LibraryTreeFocus::Highlight{ { leafPath }, leafPath });
        } else {
            check(false, QStringLiteral("libreria riletta: le due voci ritrovate per percorso"));
        }
    }
}

void ScenarioTest::runRecordTextureScenarios()
{
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Load di record: la texture di superficie compilata e' quella del record =="));
    for (const char *rel : { "records/Animations/Parametric/Surfaces/Geodesic Flows/Black Holes/Kerr Spin Animated.json", "records/Static/Oloid.json" }) {
        const QString r = QString::fromLatin1(rel);
        if (!loadRecord(r)) continue;
        wait(600);
        checkTextureCode(QStringLiteral("load di %1").arg(QFileInfo(r).completeBaseName()), QString(), false);
    }
}

QString ScenarioTest::textureCheckboxProblem() const
{
    Ui::MainWindow *ui = m_mw->ui;
    const bool onBg = m_mw->editingBackground();
    const QString label = ui->chkBoxTexture->text();
    const QString wantLabel = onBg ? QStringLiteral("Background Texture") : QStringLiteral("Texture");
    if (label != wantLabel)
        return QStringLiteral("etichetta del checkbox \"%1\" col bersaglio %2")
            .arg(label, onBg ? QStringLiteral("Background") : QStringLiteral("Surface"));
    const QString target = editTargetProblem();
    if (!target.isEmpty()) return target;
    const QString render = renderModeProblem();
    if (!render.isEmpty()) return render;
    const QString implicit = implicitRenderProblem();
    if (!implicit.isEmpty()) return implicit;
    const QString scope = meshScopeProblem();
    if (!scope.isEmpty()) return scope;
    const QString mode = modeProblem();
    if (!mode.isEmpty()) return mode;
    // Bersaglio Background: il checkbox mostra lo sfondo. (Per la superficie
    // e le fasce lo verifica checkTextureEnabled.)
    if (onBg && ui->chkBoxTexture->isChecked() != ui->glWidget->isBackgroundTextureEnabled())
        return QStringLiteral("checkbox %1, sfondo %2")
            .arg(onOff(ui->chkBoxTexture->isChecked()), onOff(ui->glWidget->isBackgroundTextureEnabled()));
    return QString();
}

QString ScenarioTest::modeProblem() const
{
    Ui::MainWindow *ui = m_mw->ui;
    const bool tab = ui->tabModeSelector->currentIndex() == 1;
    const bool engine = ui->glWidget->getEngineMode() == GLWidget::ModeImplicit;
    if (m_mw->implicitMode() != tab)
        return QStringLiteral("modalita': stato %1, linguetta %2")
            .arg(m_mw->implicitMode() ? QStringLiteral("Implicit") : QStringLiteral("Parametric"),
                 tab ? QStringLiteral("Implicit") : QStringLiteral("Parametric"));
    if (tab != engine)
        return QStringLiteral("modalita': linguetta %1, motore %2")
            .arg(tab ? QStringLiteral("Implicit") : QStringLiteral("Parametric"),
                 engine ? QStringLiteral("Implicit") : QStringLiteral("Parametric"));
    return QString();
}

QString ScenarioTest::meshScopeProblem() const
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    const bool all = m_mw->meshScopeAll();
    if (ui->radioMeshAll->isChecked() != all || ui->radioMeshOne->isChecked() == all)
        return QStringLiteral("ambito: stato %1, radio All %2 e Mesh %3")
            .arg(all ? QStringLiteral("All") : QStringLiteral("Mesh"),
                 onOff(ui->radioMeshAll->isChecked()), onOff(ui->radioMeshOne->isChecked()));
    if (ui->tabModeSelector->currentIndex() == 1 || gl->meshPartCount() <= 1) return QString();
    if (all && (gl->activeMeshPart() != -1 || !gl->meshAppearanceUniform()))
        return QStringLiteral("ambito All, ma nel motore fascia attiva %1, aspetto uniforme %2")
            .arg(gl->activeMeshPart() + 1).arg(onOff(gl->meshAppearanceUniform()));
    if (!all && gl->meshAppearanceUniform())
        return QStringLiteral("ambito Mesh, ma nel motore aspetto uniforme");
    return QString();
}

QString ScenarioTest::implicitRenderProblem() const
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    const bool shell = m_mw->implicitShellSelected();
    if (ui->radioShell->isChecked() != shell || ui->radioSolid->isChecked() == shell)
        return QStringLiteral("Shell/Solid: stato %1, radio Shell %2 e Solid %3")
            .arg(shell ? QStringLiteral("Shell") : QStringLiteral("Solid"),
                 onOff(ui->radioShell->isChecked()), onOff(ui->radioSolid->isChecked()));
    // In Ray Marching la modalita' globale del motore e' Shell (1) o Solid (0).
    if (ui->tabModeSelector->currentIndex() == 1 && gl->globalRenderMode() != (shell ? 1 : 0))
        return QStringLiteral("Shell/Solid: stato %1, motore in modalita' %2")
            .arg(shell ? QStringLiteral("Shell") : QStringLiteral("Solid")).arg(gl->globalRenderMode());
    if (ui->radioMarcherPrecise->isChecked() != gl->hybridMarcher()
        || ui->radioMarcherFast->isChecked() == gl->hybridMarcher())
        return QStringLiteral("marcher: motore %1, radio Fast %2 e Precise %3")
            .arg(gl->hybridMarcher() ? QStringLiteral("Precise") : QStringLiteral("Fast"),
                 onOff(ui->radioMarcherFast->isChecked()), onOff(ui->radioMarcherPrecise->isChecked()));
    return QString();
}

QString ScenarioTest::renderModeProblem() const
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    // In Ray Marching i radio classici non governano nulla.
    if (ui->tabModeSelector->currentIndex() == 1) return QString();
    static const char *const names[3] = { "Base", "Phong", "Wireframe" };
    auto name = [](int m) { return (m >= 0 && m < 3) ? QString::fromLatin1(names[m]) : QStringLiteral("nessuno"); };
    const int global = m_mw->m_scene.renderMode;
    if (gl->globalRenderMode() != global)
        return QStringLiteral("modalita' globale: stato %1, motore %2").arg(name(global), name(gl->globalRenderMode()));
    const bool onePart = gl->activeMeshPart() >= 0 && gl->meshPartCount() > 1;
    const int shown = onePart ? gl->activeMeshEffectiveRenderMode() : global;
    const int radio = ui->radioWF->isChecked() ? 2 : ui->radioPhong->isChecked() ? 1
                    : ui->radioBasic->isChecked() ? 0 : -1;
    if (radio != shown)
        return QStringLiteral("radio %1, %2 %3").arg(name(radio),
                                                     onePart ? QStringLiteral("fascia") : QStringLiteral("globale"),
                                                     name(shown));
    return QString();
}

QString ScenarioTest::editTargetProblem() const
{
    Ui::MainWindow *ui = m_mw->ui;
    // Lo stato e' il bersaglio; i radio e lo slider dello spessore la sua vista.
    const bool onBg = m_mw->editingBackground();
    const bool onBorder = m_mw->editingBorder();
    const bool onSurf = !onBg && !onBorder;
    const QString target = onBg ? QStringLiteral("Background")
                         : onBorder ? QStringLiteral("Border") : QStringLiteral("Surface");
    if (ui->radioBackground->isChecked() != onBg || ui->radioBorder->isChecked() != onBorder
        || ui->radioSurface->isChecked() != onSurf)
        return QStringLiteral("bersaglio %1, radio Surface %2, Border %3 e Background %4")
            .arg(target, onOff(ui->radioSurface->isChecked()), onOff(ui->radioBorder->isChecked()),
                 onOff(ui->radioBackground->isChecked()));
    if (ui->borderThicknessSlider->isEnabled() != onBorder)
        return QStringLiteral("bersaglio %1, slider Border Thickness %2")
            .arg(target, onOff(ui->borderThicknessSlider->isEnabled()));
    // Col bersaglio Border la trasparenza e' spenta: agirebbe sulla superficie
    // (il bordo e' sempre opaco).
    if (onBorder && ui->alphaSlider->isEnabled())
        return QStringLiteral("bersaglio Border, Transparency accesa (agirebbe sulla superficie)");
    // Zoom, pan e rotazione 2D (mouse in vista 2D, Save Texture) agiscono sul
    // bersaglio della vista 2D del motore: deve essere quello del dock.
    const int flat = ui->glWidget->flatViewTarget();
    if (flat != (onBg ? 1 : onBorder ? 2 : 0))
        return QStringLiteral("vista 2D del motore sul%1 col bersaglio %2")
            .arg(flat == 1 ? QStringLiteral("lo sfondo") : flat == 2 ? QStringLiteral(" bordo")
                                                                     : QStringLiteral("la superficie"),
                 target);
    return QString();
}

void ScenarioTest::runTextureTargetScenarios()
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    auto click = [this](QAbstractButton *b) { b->click(); wait(200); };
    auto master = [this](const char *expectedLabel) {
        // Il tasto master della status bar: START o STOP secondo lo stato.
        if (!m_mw->m_btnStart) return false;
        if (m_mw->m_btnStart->text().toUpper() != QLatin1String(expectedLabel)) return false;
        m_mw->m_btnStart->click();
        wait(800);
        return true;
    };
    auto viewOk = [this](const QString &step) {
        const QString p = textureCheckboxProblem();
        check(p.isEmpty(), step + QStringLiteral(" -> checkbox ") + (p.isEmpty() ? QStringLiteral("coerente col bersaglio") : p));
    };

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Bersaglio Background: la texture di superficie resta della superficie (parametrico) =="));
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) {
        // Superficie statica con una texture animata: l'unico moto e' il suo.
        click(ui->chkBoxTexture);
        setScriptMode(MainWindow::ScriptModeTexture);
        ui->txtScriptEditor->setPlainText(QStringLiteral("return vec3(fract(u + t), 0.5, 0.5);"));  wait(300);
        m_mw->onRunCurrentScript();  wait(800);
        check(gl->isSurfaceTextureAnimating(), QStringLiteral("texture animata eseguita -> il suo orologio gira"));
        click(ui->radioBackground);
        viewOk(QStringLiteral("bersaglio Background, sfondo spento"));
        check(!gl->isBackgroundTextureEnabled() && gl->isSurfaceTextureAnimating(),
              QStringLiteral("bersaglio Background, sfondo spento -> la texture di superficie gira ancora"));
        check(master("STOP"), QStringLiteral("master: il tasto dice STOP (%1)").arg(masterState()));
        check(!gl->isSurfaceTextureAnimating(), QStringLiteral("master Stop -> texture ferma"));
        check(master("START"), QStringLiteral("master: il tasto dice START"));
        check(gl->isSurfaceTextureAnimating(),
              QStringLiteral("master Start dal bersaglio Background -> la texture di superficie riparte"));
        // Sfondo acceso e poi spento dal checkbox: non tocca la superficie.
        click(ui->chkBoxTexture);
        viewOk(QStringLiteral("sfondo acceso dal checkbox"));
        check(gl->isBackgroundTextureEnabled() && m_mw->m_scene.surfaceTextureState,
              QStringLiteral("sfondo acceso dal checkbox -> sfondo on, texture di superficie on"));
        click(ui->chkBoxTexture);
        viewOk(QStringLiteral("sfondo spento dal checkbox"));
        check(!gl->isBackgroundTextureEnabled() && m_mw->m_scene.surfaceTextureState && gl->isSurfaceTextureAnimating(),
              QStringLiteral("sfondo spento dal checkbox -> la texture di superficie resta accesa e in moto"));
        click(ui->radioSurface);
        viewOk(QStringLiteral("ritorno a Surface"));
        checkTextureEnabled(QStringLiteral("ritorno a Surface"), true);
        setScriptMode(MainWindow::ScriptModeSurface);
    }

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Bersaglio Background: la texture di superficie resta della superficie (Ray Marching, %1) ==")
                       .arg(QString::fromLatin1(kImplicitRecord)));
    if (loadRecord(QString::fromLatin1(kImplicitRecord))
        && selectTexture(QStringLiteral("textures/Ray Marching/Hellish Plasma.json"))) {
        wait(600);
        check(m_mw->hasTimeVariable(m_mw->m_scene.rm.texture),
              QStringLiteral("texture Ray Marching animata dalla Library -> il codice usa il tempo"));
        check(gl->isSurfaceTextureAnimating(),
              QStringLiteral("texture Ray Marching animata dalla Library -> il suo orologio gira"));
        click(ui->radioBackground);
        viewOk(QStringLiteral("bersaglio Background"));
        if (ui->chkBoxTexture->isChecked()) { m_discardOnPrompt = true; click(ui->chkBoxTexture); m_discardOnPrompt = false; }
        viewOk(QStringLiteral("sfondo spento dal checkbox"));
        check(!gl->isBackgroundTextureEnabled() && m_mw->m_scene.surfaceTextureState,
              QStringLiteral("sfondo spento dal checkbox -> sfondo off, texture di superficie on"));
        check(gl->isSurfaceTextureAnimating(), QStringLiteral("sfondo spento -> la texture di superficie gira ancora"));
        if (master("STOP")) {
            check(!gl->isSurfaceTextureAnimating(), QStringLiteral("master Stop -> texture ferma"));
            check(master("START"), QStringLiteral("master: il tasto dice START"));
            check(gl->isSurfaceTextureAnimating(),
                  QStringLiteral("master Start dal bersaglio Background -> la texture di superficie riparte"));
        } else {
            check(false, QStringLiteral("master: il tasto dice STOP (%1)").arg(masterState()));
        }
        // Il tasto Run/Stop della texture nel dock Equations.
        if (ui->btnTextureCode->text() == QLatin1String("Stop")) { click(ui->btnTextureCode); wait(300); }
        check(!gl->isSurfaceTextureAnimating(), QStringLiteral("Stop della texture (dock Equations) -> ferma"));
        click(ui->btnTextureCode);  wait(600);
        check(gl->isSurfaceTextureAnimating(),
              QStringLiteral("Run della texture dal bersaglio Background -> la texture di superficie riparte"));
        click(ui->radioSurface);
        viewOk(QStringLiteral("ritorno a Surface"));
        checkTextureEnabled(QStringLiteral("ritorno a Surface"), true);
    }

    // Load e reset col bersaglio su Background: il checkbox segue il bersaglio
    // nuovo (Surface) e lo stato della sua texture.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Bersaglio Background: load e scelte in Library =="));
    if (loadRecord(QString::fromLatin1(kParametricRecord))) {
        click(ui->radioBackground);
        viewOk(QStringLiteral("bersaglio Background su un record con sfondo"));
        if (selectTexture(QStringLiteral("textures/Procedurals/Plasma.json")))
            viewOk(QStringLiteral("procedurale di sfondo dalla Library"));
        if (selectTexture(QStringLiteral("textures/Images/14.png")))
            viewOk(QStringLiteral("immagine di sfondo dalla Library"));
        if (loadRecord(QString::fromLatin1(kImplicitRecord))) {
            viewOk(QStringLiteral("load di un record dal bersaglio Background"));
            checkTextureEnabled(QStringLiteral("load di un record dal bersaglio Background"), true);
        }
        click(ui->radioBackground);
        if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) {
            viewOk(QStringLiteral("load di una superficie dal bersaglio Background"));
            checkTextureEnabled(QStringLiteral("load di una superficie dal bersaglio Background"), false);
        }
    }

    // TEXTURE DI MODALITA' OPPOSTA: un avviso e basta, anche con scena e
    // texture da salvare. Niente domanda sul lavoro non salvato (nulla viene
    // perso) e niente cambio di modalita': la superficie resta quella.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Texture di modalita' opposta: un avviso, niente cambio =="));
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))
        && selectTexture(QStringLiteral("textures/Procedurals/Plasma.json"))) {
        setScriptMode(MainWindow::ScriptModeTexture);
        ui->txtScriptEditor->setPlainText(ui->txtScriptEditor->toPlainText()
                                          + QStringLiteral("\nfloat seTestUnused = 1.0;"));
        wait(300);
        check(m_mw->textureModuleDirty() && m_mw->hasUnsavedWork(),
              QStringLiteral("texture modificata su un toro: scena e texture da salvare"));
        const int prompts = m_discardPrompts;
        const int closed = m_popupsClosed;
        const QString texBefore = m_mw->m_scene.surfaceTextureCode;
        if (selectTexture(QStringLiteral("textures/Ray Marching/Fluid Iridescence.json"))) {
            check(m_discardPrompts == prompts && m_popupsClosed == closed + 1,
                  QStringLiteral("texture Ray Marching su parametrica -> un avviso (%1), domande sul salvataggio %2")
                      .arg(m_popupsClosed - closed).arg(m_discardPrompts - prompts));
            check(!m_mw->implicitMode() && m_mw->m_scene.surfaceTextureCode == texBefore
                      && m_mw->textureModuleDirty(),
                  QStringLiteral("poi la scena e' ancora parametrica, texture e lavoro invariati"));
        }
    }
    // Il caso inverso: texture parametrica su una superficie Ray Marching.
    if (loadRecord(QString::fromLatin1(kImplicitRecord))) {
        const QString rmTex = m_mw->m_scene.rm.texture;
        const int closed = m_popupsClosed;
        if (selectTexture(QStringLiteral("textures/Procedurals/Plasma.json")))
            check(m_popupsClosed == closed + 1 && m_mw->implicitMode() && m_mw->m_scene.rm.texture == rmTex,
                  QStringLiteral("texture parametrica su Ray Marching -> un avviso, scena e texture invariate"));
    }

    // TEXTURE STATICHE CHE NOMINANO IL TEMPO SOLO NEI COMMENTI ("STATIC (no t)",
    // "write ... iTime * 0.08"): dalla Library l'orologio resta spento, come dicono
    // i tasti Run/Stop. Prima il caricamento cercava t/iTime nel testo grezzo e
    // l'orologio partiva a vuoto.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Tempo solo nei commenti: la texture e' statica anche per il suo orologio =="));
    auto clockAfterPick = [this, ui, gl](const char *surface, bool record, const char *texture) -> int {
        const bool loaded = record ? loadRecord(QString::fromLatin1(surface))
                                   : loadSurface(QString::fromLatin1(surface));
        if (!loaded || !selectTexture(QString::fromLatin1(texture))) return -1;
        wait(400);
        setScriptMode(MainWindow::ScriptModeTexture);
        const bool runShowsStop = ui->btnRunCurrentScript->text().startsWith(QLatin1String("Stop"));
        setScriptMode(MainWindow::ScriptModeSurface);
        return (gl->isSurfaceTextureAnimating() ? 1 : 0) + (runShowsStop ? 2 : 0);
    };
    const char *torus = "surfaces/Parametric/Surfaces/Equations/R3/Torus.json";
    int st = clockAfterPick(torus, false, "textures/Procedurals/Fractals/XOR Relief.json");
    check(st == 0, QStringLiteral("XOR Relief (iTime solo in un commento) -> orologio %1, tasto %2")
                       .arg(st < 0 ? QStringLiteral("?") : onOff(st & 1)).arg((st & 2) ? QStringLiteral("Stop") : QStringLiteral("Run")));
    st = clockAfterPick(torus, false, "textures/Procedurals/Fractals/XOR Lattice.json");
    check(st == 3, QStringLiteral("XOR Lattice (animata) -> orologio %1, tasto %2")
                       .arg(st < 0 ? QStringLiteral("?") : onOff(st & 1)).arg((st & 2) ? QStringLiteral("Stop") : QStringLiteral("Run")));
    // Su una superficie senza costanti: Wireframe usa lo slider F, e su un record
    // che lo usa gia' la domanda sulla costante contesa annullerebbe la scelta.
    st = clockAfterPick("surfaces/Implicit/3D/Gyroid.json", false, "textures/Ray Marching/Wireframe.json");
    check(st == 0, QStringLiteral("Wireframe Ray Marching (\"STATIC (no t)\") -> orologio %1, tasto %2")
                       .arg(st < 0 ? QStringLiteral("?") : onOff(st & 1)).arg((st & 2) ? QStringLiteral("Stop") : QStringLiteral("Run")));

    // LO SFONDO ANIMATO INQUADRATO DAL PANNELLO 2D (segnalato dall'utente il
    // 2026-11-24, "probabilmente da sempre"): fermato e fatto ripartire, zoom,
    // spostamento e rotazione restano. Col master e col tasto del dock Script.
    // Il master li teneva gia'; il Run del dock riapplicava lo script e, senza
    // immagine, tornava a zoom 1 (onApplyTextureScriptClicked, ramo A).
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Sfondo animato: fermato e fatto ripartire, l'inquadratura del pannello 2D resta =="));
    {
        struct Framing { float zoom; QVector2D pan; float rot; };
        const auto framing = [gl]() {
            return Framing{ gl->backgroundZoom(), gl->backgroundPan(), gl->backgroundRotation() };
        };
        const auto same = [](const Framing &a, const Framing &b) {
            return std::abs(a.zoom - b.zoom) < 1e-5f && (a.pan - b.pan).length() < 1e-5f
                   && std::abs(a.rot - b.rot) < 1e-4f;
        };
        const auto text = [](const Framing &f) {
            return QStringLiteral("zoom %1, pan (%2, %3), rotazione %4")
                .arg(f.zoom).arg(f.pan.x()).arg(f.pan.y()).arg(f.rot);
        };
        // L'inquadratura dal pannello 2D, bersaglio Background: rotella,
        // destro e sinistro, come InputHandler.
        const auto reframe = [&]() {
            click(ui->radioBackground);
            ui->btnFlatPreview->setChecked(true);
            wait(300);
            gl->setFlatZoom(gl->getFlatZoom() * 2.5f);
            gl->panFlatOnScreen(60.0f, -30.0f);
            gl->addFlatRotation(35.0f);
            ui->btnFlatPreview->setChecked(false);
            wait(300);
            return framing();
        };
        const auto stopStart = [&](const QString &where) {
            const Framing f0 = reframe();
            const bool animated = gl->isBackgroundTextureAnimating();
            const bool stopped = master("STOP");
            const bool still = !gl->isBackgroundTextureAnimating();
            const bool started = master("START");
            check(animated && stopped && still && started && gl->isBackgroundTextureAnimating()
                      && f0.zoom > 1.0f && same(framing(), f0),
                  QStringLiteral("%1, master STOP e START: l'inquadratura resta (%2; prima %3) "
                                 "[animato %4, stop %5, fermo %6, start %7, di nuovo animato %8]")
                      .arg(where, text(framing()), text(f0)).arg(animated).arg(stopped).arg(still).arg(started)
                      .arg(gl->isBackgroundTextureAnimating()));
            click(ui->radioBackground);
            setScriptMode(MainWindow::ScriptModeTexture);
            const bool stopShown = ui->btnRunCurrentScript->text().startsWith(QLatin1String("Stop"));
            click(ui->btnRunCurrentScript);   // Stop
            const bool dockStopped = !gl->isBackgroundTextureAnimating();
            click(ui->btnRunCurrentScript);   // Run
            wait(400);
            check(stopShown && dockStopped && gl->isBackgroundTextureAnimating() && same(framing(), f0),
                  QStringLiteral("%1, Stop e Run del dock Script sullo sfondo: l'inquadratura resta (%2; prima %3) "
                                 "[tasto \"%4\", fermo %5, di nuovo animato %6]")
                      .arg(where, text(framing()), text(f0)).arg(stopShown ? QStringLiteral("Stop") : QStringLiteral("Run"))
                      .arg(dockStopped).arg(gl->isBackgroundTextureAnimating()));
            // Uno script NUOVO invece riparte dall'inquadratura neutra, come prima.
            if (ui->btnRunCurrentScript->text().startsWith(QLatin1String("Stop"))) click(ui->btnRunCurrentScript);
            ui->txtScriptEditor->setPlainText(QStringLiteral("return vec3(fract(u + t), 0.5, 0.5);"));
            wait(300);
            click(ui->btnRunCurrentScript);
            wait(400);
            check(m_mw->m_scene.bgTextureCode.contains(QStringLiteral("fract(u + t)"))
                      && same(framing(), Framing{ 1.0f, QVector2D(), 0.0f }),
                  QStringLiteral("%1, Run di uno script nuovo sullo sfondo: inquadratura neutra (%2)")
                      .arg(where, text(framing())));
            setScriptMode(MainWindow::ScriptModeSurface);
            if (ui->radioSurface->isEnabled()) click(ui->radioSurface);
        };
        if (loadRecord(QStringLiteral("records/Rotations/Parametric/Surfaces/Wireframes/Roman Surface.json")))
            stopStart(QStringLiteral("record Roman Surface (Cyclic Noise 2D)"));
    }
}

void ScenarioTest::runTextureOwnerScenarios()
{
    Ui::MainWindow *ui = m_mw->ui;
    auto click = [this](QAbstractButton *b) { b->click(); wait(200); };
    const QString mark = QStringLiteral("seOwnerTest");
    // Lo script della texture del bersaglio scritto a mano, come nell'editor.
    auto touchScript = [this, ui, mark]() {
        setScriptMode(MainWindow::ScriptModeTexture);
        ui->txtScriptEditor->setPlainText(ui->txtScriptEditor->toPlainText()
                                          + QStringLiteral("\nfloat %1 = 1.0;").arg(mark));
        wait(300);
    };
    // Le texture da salvare, per nome ("background", "texture", "meshParts[2]").
    auto dirtyOwners = [this]() {
        QStringList l;
        const QLatin1String tag("texture:");
        for (const QString &k : m_mw->unsavedKeys()) {
            if (!k.startsWith(tag)) continue;
            const QString o = MainWindow::textureOwnerOfKey(k.mid(tag.size()));
            if (!l.contains(o)) l << o;
        }
        l.sort();
        return l.isEmpty() ? QStringLiteral("nessuna") : l.join(QStringLiteral(", "));
    };
    // Una scelta in Library: quante domande "vuoi salvare?" ha fatto.
    auto pick = [this](const QString &rel) {
        const int before = m_discardPrompts;
        selectTexture(rel);
        return m_discardPrompts - before;
    };

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Superficie e sfondo: l'avviso difende la sola texture che si sostituisce =="));
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) {
        if (!ui->radioSurface->isChecked()) click(ui->radioSurface);
        selectTexture(QStringLiteral("textures/Procedurals/Plasma.json"));
        touchScript();
        QString d = dirtyOwners();
        check(d == QLatin1String("texture"),
              QStringLiteral("texture della superficie modificata -> da salvare: %1").arg(d));

        click(ui->radioBackground);
        int q = pick(QStringLiteral("textures/Procedurals/Soft Clouds.json"));
        check(q == 0, QStringLiteral("sfondo dalla Library, superficie modificata -> nessuna domanda (domande: %1)").arg(q));
        d = dirtyOwners();
        check(d == QLatin1String("texture") && m_mw->surfaceTextureScript().contains(mark),
              QStringLiteral("...e la texture della superficie resta modificata e da salvare (da salvare: %1)").arg(d));

        touchScript();
        d = dirtyOwners();
        check(d == QLatin1String("background, texture"),
              QStringLiteral("sfondo modificato anche lui -> da salvare: %1").arg(d));

        click(ui->radioSurface);
        q = pick(QStringLiteral("textures/Procedurals/Marble.json"));
        check(q == 1, QStringLiteral("superficie dalla Library, superficie e sfondo modificati -> una domanda (domande: %1)").arg(q));
        d = dirtyOwners();
        check(d == QLatin1String("background") && m_mw->backgroundTextureScript().contains(mark),
              QStringLiteral("...e lo sfondo resta modificato e da salvare (da salvare: %1)").arg(d));

        // Save Texture scrive la sola texture del bersaglio.
        touchScript();
        click(ui->radioBackground);
        m_mw->markTextureSaved();
        d = dirtyOwners();
        check(d == QLatin1String("texture"),
              QStringLiteral("Save Texture dello sfondo -> resta da salvare la superficie (da salvare: %1)").arg(d));

        q = pick(QStringLiteral("textures/Procedurals/Plasma.json"));
        d = dirtyOwners();
        check(q == 0 && d == QLatin1String("texture"),
              QStringLiteral("sfondo salvato e poi sostituito dalla Library -> nessuna domanda (%1), da salvare: %2").arg(q).arg(d));
        click(ui->radioSurface);
        q = pick(QStringLiteral("textures/Procedurals/Wood.json"));
        d = dirtyOwners();
        check(q == 1 && d == QLatin1String("nessuna"),
              QStringLiteral("superficie sostituita -> una domanda (%1), poi da salvare: %2").arg(q).arg(d));
        setScriptMode(MainWindow::ScriptModeSurface);
    }

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Fasce diverse: ognuna ha il suo avviso (%1) ==").arg(QString::fromLatin1(kMultiMeshRecord)));
    if (loadRecord(QString::fromLatin1(kMultiMeshRecord))) {
        if (!ui->radioSurface->isChecked()) click(ui->radioSurface);
        if (!ui->radioMeshOne->isChecked()) click(ui->radioMeshOne);
        ui->spinMeshSel->setValue(3);  wait(300);
        touchScript();
        // La texture della fascia e' animata: il tasto dice Stop, e il primo
        // clic la ferma soltanto. Il Run vero e' il secondo.
        if (ui->btnRunCurrentScript->text().startsWith(QLatin1String("Stop"))) {
            m_mw->onRunCurrentScript();  wait(300);
        }
        m_mw->onRunCurrentScript();  wait(800);
        QString d = dirtyOwners();
        check(d == QLatin1String("meshParts[2]"),
              QStringLiteral("texture della fascia 3 modificata -> da salvare: %1").arg(d));

        ui->spinMeshSel->setValue(2);  wait(300);
        int q = pick(QStringLiteral("textures/Procedurals/Marble.json"));
        d = dirtyOwners();
        check(q == 0 && d == QLatin1String("meshParts[2]"),
              QStringLiteral("fascia 2 dalla Library, fascia 3 modificata -> nessuna domanda (%1), da salvare: %2").arg(q).arg(d));

        click(ui->radioBackground);
        q = pick(QStringLiteral("textures/Procedurals/Soft Clouds.json"));
        d = dirtyOwners();
        check(q == 0 && d == QLatin1String("meshParts[2]"),
              QStringLiteral("sfondo dalla Library, fascia 3 modificata -> nessuna domanda (%1), da salvare: %2").arg(q).arg(d));
        click(ui->radioSurface);

        ui->spinMeshSel->setValue(3);  wait(300);
        q = pick(QStringLiteral("textures/Procedurals/Wood.json"));
        d = dirtyOwners();
        check(q == 1 && d == QLatin1String("nessuna"),
              QStringLiteral("fascia 3 dalla Library -> una domanda (%1), poi da salvare: %2").arg(q).arg(d));
        click(ui->radioMeshAll);
        setScriptMode(MainWindow::ScriptModeSurface);
    }

    // MULTI-MESH: texture su UNA mesh, Wireframe e ritorno a solido. Come sulla
    // superficie singola la texture deve ricomparire, e la scelta seguente in
    // Library non deve chiedere di salvare: nulla e' stato toccato (segnalato:
    // la texture non tornava e la Library apriva l'avviso di salvataggio).
    for (const char *rel : { "surfaces/Parametric/Surfaces/Multi Meshes/R4/Calabi-Yau.json",
                             "surfaces/Parametric/Solid Curves/Multi Curves/Trefoil Trio.json" }) {
        const QString name = QFileInfo(QString::fromLatin1(rel)).baseName();
        m_lines.append(QString());
        m_lines.append(QStringLiteral("== Multi-mesh: texture di una mesh, Wireframe e ritorno a solido (%1) ==").arg(name));
        if (!loadSurface(QString::fromLatin1(rel))) continue;
        GLWidget *gl = ui->glWidget;
        if (!ui->radioSurface->isChecked()) click(ui->radioSurface);
        if (!ui->radioMeshOne->isChecked()) click(ui->radioMeshOne);
        if (!ui->radioBasic->isChecked()) click(ui->radioBasic);
        auto partTextured = [gl]() {
            const int k = gl->activeMeshPart();
            const auto &parts = gl->getEngine()->getMeshParts();
            return k >= 0 && k < (int)parts.size() && parts[k].effectiveTextureEnabledMulti();
        };
        pick(QStringLiteral("textures/Procedurals/Plasma.json"));
        const bool before = partTextured() && ui->chkBoxTexture->isChecked();
        click(ui->radioWF);  wait(300);
        click(ui->radioBasic);  wait(300);
        const bool after = partTextured() && ui->chkBoxTexture->isChecked();
        const QString d = dirtyOwners();
        check(before && after && d == QLatin1String("nessuna"),
              QStringLiteral("%1: texture sulla mesh, Wireframe, di nuovo solido -> la texture torna (prima %2, dopo %3), da salvare: %4")
                  .arg(name, onOff(before), onOff(after), d));
        const int q = pick(QStringLiteral("textures/Procedurals/Marble.json"));
        check(q == 0, QStringLiteral("%1: poi un'altra texture dalla Library -> nessuna domanda (domande: %2)").arg(name).arg(q));
        click(ui->radioMeshAll);
    }
}

void ScenarioTest::runScriptDockScenarios()
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    auto click = [this](QAbstractButton *b) { b->click(); wait(200); };
    auto type = [this, ui](const QString &text) { ui->txtScriptEditor->setPlainText(text); wait(300); };
    auto shows = [ui](const QString &text) { return ui->txtScriptEditor->toPlainText().trimmed() == text.trimmed(); };
    auto runOn = [ui] { return ui->btnRunCurrentScript->isEnabled(); };
    auto shownBrief = [ui] { return briefCode(ui->txtScriptEditor->toPlainText()); };
    const QString kTorus = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json");
    const QString kStripes4 = QStringLiteral("return mix(u_col2, u_col1, step(0.5, fract(u * 4.0)));");
    const QString kStripes6 = QStringLiteral("return mix(u_col2, u_col1, step(0.5, fract(u * 6.0)));");

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Dock Script: script di superficie scritto e non eseguito =="));
    if (loadSurface(kTorus)) {
        setScriptMode(MainWindow::ScriptModeSurface);
        const QString draft = QStringLiteral(
            "return vec4((0.8 + 0.3*cos(v))*cos(u), (0.8 + 0.3*cos(v))*sin(u), 0.5*sin(v), 0.0);");
        type(draft);
        check(runOn(), QStringLiteral("script scritto -> tasto Run acceso"));
        setScriptMode(MainWindow::ScriptModeTexture);
        check(!shows(draft), QStringLiteral("modulo Texture -> l'editor non mostra lo script di superficie (%1)").arg(shownBrief()));
        setScriptMode(MainWindow::ScriptModeSound);
        setScriptMode(MainWindow::ScriptModeSurface);
        check(shows(draft), QStringLiteral("giro dei moduli e ritorno -> lo script e' ancora nell'editor (%1)").arg(shownBrief()));
        check(runOn(), QStringLiteral("giro dei moduli e ritorno -> tasto Run ancora acceso (non e' mai stato eseguito)"));
        check(!gl->getEngine()->isScriptModeActive(),
              QStringLiteral("giro dei moduli e ritorno -> a schermo c'e' ancora la superficie delle equazioni"));
        // La superficie e' ancora quella delle equazioni: il loro dock comanda.
        setScriptMode(MainWindow::ScriptModeTexture);
        ui->lineZ->setPlainText(QStringLiteral("0.4*sin(v)"));  wait(400);
        check(ui->btnRunParametric->isEnabled(),
              QStringLiteral("script in sospeso, equazione modificata -> tasto Run delle equazioni acceso"));
        applyEquationEdit(ui->lineZ);
        check(!gl->getEngine()->isScriptModeActive() && m_mw->m_eqApplied && m_mw->m_eqApplied->z == QLatin1String("0.4*sin(v)"),
              QStringLiteral("Run delle equazioni -> applicata l'equazione, non lo script in sospeso"));
        // Una texture dalla Library col dock sullo script di superficie.
        setScriptMode(MainWindow::ScriptModeSurface);
        if (selectTexture(QStringLiteral("textures/Procedurals/Plasma.json")))
            check(shows(draft), QStringLiteral("texture dalla Library col dock sulla superficie -> l'editor tiene lo script (%1)").arg(shownBrief()));
        // Ora lo si esegue.
        const int popups = m_popupsClosed;
        m_mw->onRunCurrentScript();  wait(800);
        check(m_popupsClosed == popups && gl->getEngine()->isScriptModeActive(),
              QStringLiteral("Run dello script -> a schermo"));
        check(!runOn(), QStringLiteral("script statico eseguito -> tasto Run spento"));
        setScriptMode(MainWindow::ScriptModeTexture);
        setScriptMode(MainWindow::ScriptModeSurface);
        check(shows(draft) && !runOn(), QStringLiteral("giro dei moduli -> script eseguito, tasto Run spento"));
    }

    // Superficie DA SCRIPT con un ritocco in sospeso: l'Invio su una costante
    // (commit di servizio) riapplica lo script a schermo, non il ritocco; il
    // master Start invece esegue cio' che e' scritto, e il Save lo scrive.
    if (loadSurface(kTorus)) {
        const QString s1 = QStringLiteral(
            "return vec4((A + 0.3*cos(v))*cos(u), (A + 0.3*cos(v))*sin(u), 0.3*sin(v), 0.0);");
        const QString s2 = QStringLiteral(
            "return vec4((A + 0.3*cos(v))*cos(u), (A + 0.3*cos(v))*sin(u), 0.6*sin(v), 0.0);");
        setScriptMode(MainWindow::ScriptModeSurface);
        type(s1);
        m_mw->onRunCurrentScript();  wait(800);
        const QString glsl1 = gl->getEngine()->getScriptCodeGLSL();
        check(gl->getEngine()->isScriptModeActive() && m_mw->m_scene.surfaceScriptApplied == s1,
              QStringLiteral("script con la costante A eseguito -> a schermo"));
        type(s2);
        ui->lineA->setText(QStringLiteral("0.9"));
        pressEnter(ui->lineA);
        check(gl->getEngine()->getScriptCodeGLSL() == glsl1 && m_mw->m_scene.surfaceScriptApplied == s1,
              QStringLiteral("ritocco in sospeso, Invio su una costante -> a schermo resta lo script di prima"));
        setScriptMode(MainWindow::ScriptModeSurface);
        check(shows(s2) && runOn(), QStringLiteral("ritocco in sospeso, Invio su una costante -> il ritocco aspetta ancora il Run"));
        checkEquations(QStringLiteral("ritocco ancora in sospeso"), /*pendingEdit=*/true);
        if (m_mw->m_btnStart) { m_mw->m_btnStart->click();  wait(800); }
        check(gl->getEngine()->getScriptCodeGLSL() != glsl1 && m_mw->m_scene.surfaceScriptApplied == s2,
              QStringLiteral("master Start -> esegue lo script com'e' scritto"));
        check(captureSave().scriptCode == s2, QStringLiteral("master Start -> il Save scrive lo script eseguito"));
        if (m_mw->m_btnStart && m_mw->m_btnStart->text().toUpper() == QLatin1String("STOP")) {
            m_mw->m_btnStart->click();  wait(400);
        }
    }

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Dock Script: texture di superficie scritta e non eseguita =="));
    if (loadSurface(kTorus)) {
        click(ui->chkBoxTexture);
        setScriptMode(MainWindow::ScriptModeTexture);
        type(kStripes4);
        m_mw->onRunCurrentScript();  wait(800);
        checkTextureCode(QStringLiteral("texture scritta ed eseguita"), kStripes4);
        check(!runOn(), QStringLiteral("texture statica eseguita -> tasto Run spento"));
        type(kStripes6);
        check(runOn(), QStringLiteral("texture ritoccata -> tasto Run acceso"));
        checkTextureCode(QStringLiteral("texture ritoccata, non eseguita"), kStripes6, /*pendingEdit=*/true);
        setScriptMode(MainWindow::ScriptModeSound);
        setScriptMode(MainWindow::ScriptModeSurface);
        checkTextureCode(QStringLiteral("dock su un altro modulo"), kStripes6, /*pendingEdit=*/true);
        setScriptMode(MainWindow::ScriptModeTexture);
        check(shows(kStripes6), QStringLiteral("giro dei moduli e ritorno -> il ritocco e' ancora nell'editor (%1)").arg(shownBrief()));
        check(runOn(), QStringLiteral("giro dei moduli e ritorno -> tasto Run ancora acceso"));
        click(ui->radioBackground);
        check(!shows(kStripes6), QStringLiteral("bersaglio Background -> l'editor mostra lo sfondo (%1)").arg(shownBrief()));
        checkTextureCode(QStringLiteral("bersaglio Background"), kStripes6, /*pendingEdit=*/true);
        click(ui->radioSurface);
        check(shows(kStripes6), QStringLiteral("ritorno a Surface -> il ritocco e' ancora nell'editor (%1)").arg(shownBrief()));
        check(runOn(), QStringLiteral("ritorno a Surface -> tasto Run ancora acceso"));
        check(graphicsOf(m_mw->m_scene.surfaceTextureCode, true) == kStripes4,
              QStringLiteral("ritorno a Surface -> a schermo c'e' ancora la texture eseguita"));
        m_mw->onRunCurrentScript();  wait(800);
        checkTextureCode(QStringLiteral("Run del ritocco"), kStripes6);
        check(!runOn(), QStringLiteral("Run del ritocco -> tasto Run spento"));
    }

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Dock Script: sfondo scritto e non eseguito =="));
    if (loadSurface(kTorus)) {
        const QString bg1 = QStringLiteral("return vec3(uv.x, uv.y, 0.5);");
        const QString bg2 = QStringLiteral("return vec3(uv.x, uv.y, 0.25);");
        click(ui->radioBackground);
        if (!ui->chkBoxTexture->isChecked()) click(ui->chkBoxTexture);
        setScriptMode(MainWindow::ScriptModeTexture);
        type(bg1);
        m_mw->onRunCurrentScript();  wait(800);
        check(graphicsOf(m_mw->m_scene.bgTextureCode, true) == bg1, QStringLiteral("sfondo scritto ed eseguito -> applicato"));
        check(!runOn(), QStringLiteral("sfondo statico eseguito -> tasto Run spento"));
        type(bg2);
        check(runOn(), QStringLiteral("sfondo ritoccato -> tasto Run acceso"));
        click(ui->radioSurface);
        check(!shows(bg2), QStringLiteral("bersaglio Surface -> l'editor non mostra lo sfondo (%1)").arg(shownBrief()));
        click(ui->radioBackground);
        check(shows(bg2), QStringLiteral("ritorno a Background -> il ritocco e' ancora nell'editor (%1)").arg(shownBrief()));
        check(runOn(), QStringLiteral("ritorno a Background -> tasto Run ancora acceso"));
        setScriptMode(MainWindow::ScriptModeSound);
        setScriptMode(MainWindow::ScriptModeTexture);
        check(shows(bg2) && runOn(), QStringLiteral("giro dei moduli e ritorno -> ritocco nell'editor, tasto Run acceso"));
        check(graphicsOf(m_mw->m_scene.bgTextureCode, true) == bg1,
              QStringLiteral("giro dei moduli e ritorno -> a schermo c'e' ancora lo sfondo eseguito"));
        check(graphicsOf(captureSave().bgTextureCode, true) == bg2,
              QStringLiteral("il Save scrive lo sfondo com'e' scritto"));
        click(ui->radioSurface);
        setScriptMode(MainWindow::ScriptModeSurface);
    }

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Dock Script: suono scritto e non eseguito =="));
    if (loadSurface(kTorus)) {
        const QString snd = QStringLiteral("//SOUND_BEGIN\nvec2 mainSound(int samp, float time) { return vec2(0.0); }\n//SOUND_END");
        setScriptMode(MainWindow::ScriptModeSound);
        type(snd);
        setScriptMode(MainWindow::ScriptModeSurface);
        check(!shows(snd), QStringLiteral("modulo Surface -> l'editor non mostra il suono (%1)").arg(shownBrief()));
        check(captureSave().textureCode.contains(QLatin1String("mainSound")),
              QStringLiteral("dock su un altro modulo -> il Save scrive il suono com'e' scritto"));
        setScriptMode(MainWindow::ScriptModeSound);
        check(shows(snd), QStringLiteral("giro dei moduli e ritorno -> il suono e' ancora nell'editor (%1)").arg(shownBrief()));
        pressNew();
        check(ui->txtScriptEditor->toPlainText().isEmpty(), QStringLiteral("tasto NEW -> editor vuoto"));
        setScriptMode(MainWindow::ScriptModeSurface);
    }

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Dock Script: texture di una fascia (%1) ==").arg(QString::fromLatin1(kMultiMeshRecord)));
    if (loadRecord(QString::fromLatin1(kMultiMeshRecord))) {
        if (!ui->radioMeshOne->isChecked()) click(ui->radioMeshOne);
        ui->spinMeshSel->setValue(1);  wait(300);
        setScriptMode(MainWindow::ScriptModeTexture);
        const QString strip = gl->activeMeshEffectiveTextureCode();
        check(!strip.trimmed().isEmpty() && shows(strip),
              QStringLiteral("fascia 1 -> l'editor mostra la sua texture (%1)").arg(shownBrief()));
        setScriptMode(MainWindow::ScriptModeSound);
        setScriptMode(MainWindow::ScriptModeSurface);
        setScriptMode(MainWindow::ScriptModeTexture);
        check(shows(strip), QStringLiteral("giro dei moduli e ritorno -> ancora la texture della fascia (%1)").arg(shownBrief()));
        click(ui->radioBackground);
        click(ui->radioSurface);
        check(shows(strip), QStringLiteral("Background e ritorno -> ancora la texture della fascia (%1)").arg(shownBrief()));
        ui->spinMeshSel->setValue(4);  wait(300);
        check(shows(gl->activeMeshEffectiveTextureCode()),
              QStringLiteral("fascia 4 -> l'editor mostra la sua (%1)").arg(shownBrief()));
        click(ui->radioMeshAll);
        check(shows(m_mw->surfaceTextureScript()),
              QStringLiteral("ambito All -> l'editor mostra la texture della superficie (%1)").arg(shownBrief()));
        checkTextureCode(QStringLiteral("ambito All"));
        setScriptMode(MainWindow::ScriptModeSurface);
    }

    // RAY MARCHING: la texture di superficie si scrive nel dock Equations, il
    // dock Script in Texture non la mostra. onApplyTextureScriptClicked ha un
    // cambio di linguetta forzato verso il parametrico (applicata una texture
    // parametrica in Ray Marching): da qui non ci si deve arrivare, o la scena
    // RM se ne andrebbe senza avviso.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Dock Script: modulo Texture in Ray Marching (%1) ==")
                       .arg(QString::fromLatin1(kImplicitRecord)));
    if (loadRecord(QString::fromLatin1(kImplicitRecord))) {
        if (m_mw->editingBackground()) click(ui->radioSurface);
        setScriptMode(MainWindow::ScriptModeTexture);
        check(ui->txtScriptEditor->toPlainText().trimmed().isEmpty(),
              QStringLiteral("bersaglio Surface -> l'editor non mostra la texture RM (%1)").arg(shownBrief()));
        const QString rmTexBefore = ui->lineTexture->toPlainText();
        const int popups = m_popupsClosed;
        type(kStripes4);
        m_mw->onRunCurrentScript();  wait(800);
        check(ui->tabModeSelector->currentIndex() == 1 && m_mw->implicitMode()
                  && ui->lineTexture->toPlainText() == rmTexBefore,
              QStringLiteral("scritto e Run -> resta in Ray Marching con la sua texture (popup: %1)")
                  .arg(m_popupsClosed - popups));
        m_mw->onApplyTextureScriptClicked();  wait(800);
        check(ui->tabModeSelector->currentIndex() == 1 && m_mw->implicitMode()
                  && ui->lineTexture->toPlainText() == rmTexBefore,
              QStringLiteral("applicazione della texture di superficie -> resta in Ray Marching (slot: %1)")
                  .arg(briefCode(m_mw->surfaceTextureScript())));
        setScriptMode(MainWindow::ScriptModeSurface);
    }

    // COSTANTI IN UNA TEXTURE SHADERTOY. Lo script e' mainImage, una funzione a
    // parte da quella generata che dichiara le costanti: D citata dava
    // "undeclared identifier", mentre lo slider D si sbloccava lo stesso. La
    // Nebula della libreria, che per compilare leggeva ubuf.u_mathParams2,
    // aveva invece gli slider D/E/F bloccati. Una lettera che lo script
    // dichiara da se' ("vec2 F") resta sua e deve compilare ancora.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Dock Script: costanti in una texture Shadertoy (superficie e sfondo) =="));
    const QString kStToyD = QStringLiteral(
        "void mainImage(out vec4 fragColor, in vec2 fragCoord) {\n"
        "    fragColor = vec4(vec3(0.25 * D), 1.0);\n"
        "}");
    const QString kStToyOwnF = QStringLiteral(
        "void mainImage(out vec4 fragColor, in vec2 fragCoord) {\n"
        "    vec2 F = fragCoord / iResolution.xy;\n"
        "    fragColor = vec4(F, 0.25 * D, 1.0);\n"
        "}");
    auto runShadertoy = [&](const QString &step, const QString &code, bool background) {
        const qsizetype errorsBefore = ShaderCompileLog::pending().size();
        type(code);
        m_mw->onRunCurrentScript();  wait(800);
        const qsizetype errors = ShaderCompileLog::pending().size() - errorsBefore;
        const QString applied = background ? m_mw->m_scene.bgTextureCode : m_mw->surfaceTextureScript();
        check(errors == 0 && applied.contains(QLatin1String("0.25 * D")) && ui->dSlider->isEnabled(),
              QStringLiteral("%1 -> compila (errori: %2), applicata (%3), slider D sbloccato (%4)")
                  .arg(step).arg(errors).arg(briefCode(applied), onOff(ui->dSlider->isEnabled())));
    };
    if (loadSurface(kTorus)) {
        check(!ui->dSlider->isEnabled(), QStringLiteral("toro -> slider D bloccato (nessuno lo usa)"));
        setScriptMode(MainWindow::ScriptModeTexture);
        runShadertoy(QStringLiteral("superficie, mainImage con D"), kStToyD, false);
        runShadertoy(QStringLiteral("superficie, mainImage con D e una sua F"), kStToyOwnF, false);
        // Lo sfondo da solo: la superficie torna a una texture senza D.
        if (selectTexture(QStringLiteral("textures/Procedurals/Plasma.json")))
            check(!ui->dSlider->isEnabled(),
                  QStringLiteral("superficie di nuovo Plasma -> slider D bloccato"));
        click(ui->radioBackground);
        if (selectTexture(QStringLiteral("textures/Procedurals/Plasma.json"))) {
            setScriptMode(MainWindow::ScriptModeTexture);
            runShadertoy(QStringLiteral("sfondo, mainImage con D"), kStToyD, true);
            runShadertoy(QStringLiteral("sfondo, mainImage con D e una sua F"), kStToyOwnF, true);
        }
        click(ui->radioSurface);
        setScriptMode(MainWindow::ScriptModeSurface);
    }
}

void ScenarioTest::runMeshClockScenarios()
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    auto click = [this](QAbstractButton *b) { b->click(); wait(200); };
    // Fasce (da 1) col proprio orologio acceso.
    auto animating = [gl] {
        QList<int> on;
        const auto &parts = gl->getEngine()->getMeshParts();
        for (int k = 0; k < (int)parts.size(); ++k)
            if (parts[k].texAnimating) on << k + 1;
        return on;
    };
    auto names = [](const QList<int> &l) {
        QStringList s;
        for (int k : l) s << QString::number(k);
        return s.isEmpty() ? QStringLiteral("nessuna") : s.join(QLatin1Char(','));
    };
    const QString rec = QStringLiteral("records/Rotations/Parametric/Surfaces/Multi Meshes/Hopf Parallel.json");
    const QString staticTex = QStringLiteral("textures/Procedurals/Stripes.json");
    const QString animTex = QStringLiteral("textures/Procedurals/Animated Gradient.json");

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Orologi delle fasce a master fermo (%1) ==").arg(rec));
    if (!loadRecord(rec)) return;
    if (!ui->radioMeshOne->isChecked()) click(ui->radioMeshOne);
    check(!animating().isEmpty(), QStringLiteral("load -> fasce animate in moto (%1)").arg(names(animating())));
    if (m_mw->m_btnStart->text().toUpper() == QLatin1String("STOP")) click(m_mw->m_btnStart);
    wait(300);
    check(animating().isEmpty(), QStringLiteral("master Stop -> nessuna fascia in moto (%1)").arg(names(animating())));

    ui->spinMeshSel->setValue(6);  wait(300);
    if (selectTexture(staticTex))
        check(animating().isEmpty(),
              QStringLiteral("fascia 6, texture statica dalla Library -> nessuna riparte (%1)").arg(names(animating())));
    ui->spinMeshSel->setValue(2);  wait(300);
    if (selectTexture(animTex))
        check(animating() == QList<int>{ 2 },
              QStringLiteral("fascia 2, texture animata dalla Library -> parte solo lei (%1)").arg(names(animating())));
    if (selectTexture(animTex))
        check(animating() == QList<int>{ 2 },
              QStringLiteral("fascia 2, riclic sulla stessa -> ancora solo lei (%1)").arg(names(animating())));
    click(ui->chkBoxTexture);
    check(animating().isEmpty(),
          QStringLiteral("fascia 2, checkbox spento -> nessuna in moto (%1)").arg(names(animating())));
    click(ui->chkBoxTexture);
    check(animating() == QList<int>{ 2 },
          QStringLiteral("fascia 2, checkbox riacceso -> parte solo lei (%1)").arg(names(animating())));
    // Riferimento: il Run del dock Script sulla fascia 3 (animata nel record).
    ui->spinMeshSel->setValue(3);  wait(300);
    setScriptMode(MainWindow::ScriptModeTexture);
    m_mw->onRunCurrentScript();  wait(400);
    check(animating() == QList<int>{ 2, 3 },
          QStringLiteral("fascia 3, Run del dock Script -> riparte anche lei (%1)").arg(names(animating())));
    setScriptMode(MainWindow::ScriptModeSurface);
    // Un gesto che non riguarda le fasce non le riaccende.
    pressEnter(ui->lineA);
    check(animating() == QList<int>{ 2, 3 },
          QStringLiteral("Invio su una costante -> nessun'altra fascia riparte (%1)").arg(names(animating())));
    // Fascia animata nel record (ferma dal master) che riceve una STATICA.
    ui->spinMeshSel->setValue(1);  wait(300);
    if (selectTexture(staticTex))
        check(animating() == QList<int>{ 2, 3 },
              QStringLiteral("fascia 1, texture statica dalla Library -> nessun'altra riparte (%1)").arg(names(animating())));
    ui->spinMeshSel->setValue(4);  wait(300);
    if (selectTexture(animTex))
        check(animating() == QList<int>{ 2, 3, 4 },
              QStringLiteral("fascia 4, texture animata dalla Library -> parte anche lei (%1)").arg(names(animating())));
    wait(2000);
    check(animating() == QList<int>{ 2, 3, 4 },
          QStringLiteral("dopo due secondi -> nessuna ripartita da sola (%1)").arg(names(animating())));
}

void ScenarioTest::runMeshImageScenarios()
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;

    // UN PNG A 16 BIT PER CANALE si decodifica in RGBA64, 8 byte per pixel.
    // readTextureImage ne contava 4: a 6000x6000 (288 MB veri, 144 stimati) la
    // soglia di Qt (256 MB) non si alzava, la lettura falliva e l'avviso diceva
    // "file corrotto". Ora si legge, come un PNG a 8 bit della stessa misura.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Immagini delle texture: PNG a 16 bit per canale, grande =="));
    {
        const QString path = m_outDir + QStringLiteral("/texture-16bit-6000.png");
        {
            QImage big(6000, 6000, QImage::Format_RGBA64);
            big.fill(QColor::fromRgba64(40000, 20000, 60000, 65535));
            // Un dettaglio, perche' il file non sia di un colore solo.
            QPainter(&big).fillRect(1000, 1000, 2000, 500, QColor::fromRgba64(65535, 65535, 0, 65535));
            QImageWriter writer(path, "png");
            writer.setCompression(9);
            writer.write(big);
        }
        const QImageReader probe(path);
        QString reason;
        const QImage read = GLWidget::readTextureImage(path, &reason);
        check(probe.imageFormat() == QImage::Format_RGBA64 && !read.isNull() && read.size() == QSize(6000, 6000)
                  && reason.isEmpty(),
              QStringLiteral("PNG 6000x6000 a 16 bit (formato del file %1): letto %2x%3%4")
                  .arg(int(probe.imageFormat())).arg(read.width()).arg(read.height())
                  .arg(reason.isEmpty() ? QString() : QStringLiteral(", motivo: ") + reason));
        QFile::remove(path);
    }
    auto click = [this](QAbstractButton *b) { b->click(); wait(200); };
    auto part = [gl](int n) -> const MeshPart * {   // n = numero della fascia, da 1
        const auto &parts = gl->getEngine()->getMeshParts();
        return (n >= 1 && n <= (int)parts.size()) ? &parts[n - 1] : nullptr;
    };
    auto tagOf = [](const MeshPart *p) {
        return p ? QFileInfo(GLWidget::imagePathInTextureCode(p->textureCode)).fileName() : QString();
    };
    auto logicOf = [](const MeshPart *p) { return p ? graphicsOf(p->textureCode, true) : QString(); };
    auto loaded = [gl](int n) { return QFileInfo(gl->meshPartLoadedImagePath(n - 1)).fileName(); };
    // Colore medio di cio' che e' a schermo e di un file immagine.
    auto meanOf = [](const QImage &src) {
        const QImage img = src.convertToFormat(QImage::Format_RGB32).scaled(64, 64);
        double r = 0, g = 0, b = 0;
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x) {
                const QRgb c = img.pixel(x, y);
                r += qRed(c); g += qGreen(c); b += qBlue(c);
            }
        const double n = img.width() * img.height();
        return QVector3D(r / n, g / n, b / n);
    };
    auto rgb = [](const QVector3D &v) {
        return QStringLiteral("(%1,%2,%3)").arg(qRound(v.x())).arg(qRound(v.y())).arg(qRound(v.z()));
    };
    const QString imgA = QStringLiteral("textures/Images/14.png");   // azzurra
    const QString imgB = QStringLiteral("textures/Images/2.png");    // rossa
    const QVector3D meanA = meanOf(QImage(m_root + QLatin1Char('/') + imgA));
    const QVector3D meanB = meanOf(QImage(m_root + QLatin1Char('/') + imgB));

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Immagini sulle singole mesh (%1) ==").arg(QString::fromLatin1(kMultiMeshRecord)));
    if (loadRecord(QString::fromLatin1(kMultiMeshRecord))) {
        if (!ui->radioMeshOne->isChecked()) click(ui->radioMeshOne);
        const bool surfIntent = m_mw->m_scene.surfaceTextureState;
        const QString surfImage = gl->surfaceImagePath();
        const QString surfCode = m_mw->m_scene.surfaceTextureCode;
        const QString strip1 = part(1) ? part(1)->textureCode : QString();
        const int popups = m_popupsClosed;

        // Fascia 3 (ha una procedurale): l'immagine la sostituisce, ferma.
        ui->spinMeshSel->setValue(3);  wait(300);
        if (selectTexture(imgA)) {
            wait(600);
            const MeshPart *p = part(3);
            check(p && p->effectiveTextureEnabledMulti() && tagOf(p) == QLatin1String("14.png")
                      && logicOf(p).isEmpty(),
                  QStringLiteral("immagine con la fascia 3 selezionata -> lo script della fascia e' la sola immagine (tag '%1', resto %2)")
                      .arg(tagOf(p), briefCode(logicOf(p))));
            check(loaded(3) == QLatin1String("14.png"),
                  QStringLiteral("immagine sulla fascia 3 -> in GPU la fascia ha la sua immagine ('%1')").arg(loaded(3)));
            check(p && !p->texAnimating, QStringLiteral("immagine sulla fascia 3 -> il suo orologio e' fermo"));
            check(m_mw->m_scene.surfaceTextureState == surfIntent && gl->surfaceImagePath() == surfImage
                      && m_mw->m_scene.surfaceTextureCode == surfCode,
                  QStringLiteral("immagine sulla fascia 3 -> la texture della superficie non cambia (immagine '%1')")
                      .arg(QFileInfo(gl->surfaceImagePath()).fileName()));
            check(part(1) && part(1)->textureCode == strip1,
                  QStringLiteral("immagine sulla fascia 3 -> la fascia 1 tiene la sua texture"));
            check(m_popupsClosed == popups, QStringLiteral("immagine sulla fascia 3 -> nessun avviso"));
            checkTextureEnabled(QStringLiteral("immagine sulla fascia 3"), surfIntent);
            const QString pb = textureCheckboxProblem();
            check(ui->chkBoxTexture->isChecked() && pb.isEmpty(),
                  QStringLiteral("immagine sulla fascia 3 -> checkbox Texture acceso") + (pb.isEmpty() ? QString() : QStringLiteral(" (") + pb + QLatin1Char(')')));
            check(!ui->radioTexColor1->isEnabled() && !ui->radioTexColor2->isEnabled(),
                  QStringLiteral("immagine sulla fascia 3 -> picker Colore 1/2 spenti (una foto non ha tinte)"));
            setScriptMode(MainWindow::ScriptModeTexture);
            check(ui->txtScriptEditor->toPlainText().trimmed() == (QStringLiteral("//IMG:") + GLWidget::imagePathInTextureCode(p ? p->textureCode : QString())),
                  QStringLiteral("immagine sulla fascia 3 -> l'editor mostra il suo tag (%1)").arg(briefCode(ui->txtScriptEditor->toPlainText())));
            setScriptMode(MainWindow::ScriptModeSurface);
        }

        // Fascia 5: un'ALTRA immagine. Ognuna tiene la sua.
        ui->spinMeshSel->setValue(5);  wait(300);
        if (selectTexture(imgB)) {
            wait(600);
            check(tagOf(part(5)) == QLatin1String("2.png") && loaded(5) == QLatin1String("2.png"),
                  QStringLiteral("altra immagine sulla fascia 5 -> la fascia 5 ha la sua ('%1' in GPU)").arg(loaded(5)));
            check(tagOf(part(3)) == QLatin1String("14.png") && loaded(3) == QLatin1String("14.png"),
                  QStringLiteral("altra immagine sulla fascia 5 -> la fascia 3 tiene la sua ('%1' in GPU)").arg(loaded(3)));
            check(gl->surfaceImagePath() == surfImage,
                  QStringLiteral("altra immagine sulla fascia 5 -> l'immagine della superficie non cambia"));
        }

        // A SCHERMO: la vista 2D della fascia mostra la SUA immagine. (Il tasto
        // 2D si accende col dock Script sul modulo Texture.)
        setScriptMode(MainWindow::ScriptModeTexture);
        if (ui->btnFlatPreview->isEnabled()) {
            click(ui->btnFlatPreview);  wait(600);
            const QVector3D shown5 = meanOf(gl->grabFramebuffer());
            ui->spinMeshSel->setValue(3);  wait(600);
            const QVector3D shown3 = meanOf(gl->grabFramebuffer());
            check((shown5 - meanB).length() < (shown5 - meanA).length() && (shown5 - meanB).length() < 40.0f,
                  QStringLiteral("vista 2D della fascia 5 -> a schermo l'immagine rossa: colore medio %1, immagine %2")
                      .arg(rgb(shown5), rgb(meanB)));
            check((shown3 - meanA).length() < (shown3 - meanB).length() && (shown3 - meanA).length() < 40.0f,
                  QStringLiteral("vista 2D della fascia 3 -> a schermo l'immagine azzurra: colore medio %1, immagine %2")
                      .arg(rgb(shown3), rgb(meanA)));
            click(ui->btnFlatPreview);  wait(400);
        } else {
            check(false, QStringLiteral("tasto 2D acceso su una fascia con la sua immagine"));
        }
        setScriptMode(MainWindow::ScriptModeSurface);

        // Il Save scrive le due immagini nelle due fasce.
        LibraryItem savedWithImages;
        {
            const LibraryItem s = captureSave();
            savedWithImages = s;
            const QString t3 = s.meshParts.size() > 2 ? QFileInfo(GLWidget::imagePathInTextureCode(s.meshParts[2].textureCode)).fileName() : QString();
            const QString t5 = s.meshParts.size() > 4 ? QFileInfo(GLWidget::imagePathInTextureCode(s.meshParts[4].textureCode)).fileName() : QString();
            check(t3 == QLatin1String("14.png") && t5 == QLatin1String("2.png"),
                  QStringLiteral("Save -> le fasce 3 e 5 scrivono ciascuna la sua immagine ('%1', '%2')").arg(t3, t5));
        }

        // Uno script di "Animated Images" sulla fascia 3: anima la SUA immagine.
        ui->spinMeshSel->setValue(3);  wait(300);
        if (selectTexture(QStringLiteral("textures/Procedurals/Animated Images/Rotating Image.json"))) {
            wait(600);
            const MeshPart *p = part(3);
            check(tagOf(p) == QLatin1String("14.png") && !logicOf(p).isEmpty() && loaded(3) == QLatin1String("14.png"),
                  QStringLiteral("Rotating Image sulla fascia 3 -> lo script tiene l'immagine della fascia (tag '%1', '%2' in GPU)")
                      .arg(tagOf(p), loaded(3)));
            check(p && p->texAnimating, QStringLiteral("Rotating Image sulla fascia 3 -> il suo orologio gira"));
            check(loaded(5) == QLatin1String("2.png"),
                  QStringLiteral("Rotating Image sulla fascia 3 -> la fascia 5 tiene la sua immagine"));
        }

        // Ambito All: l'aspetto delle fasce e' sospeso, immagini comprese.
        click(ui->radioMeshAll);  wait(400);
        check(loaded(3).isEmpty() && loaded(5).isEmpty(),
              QStringLiteral("ambito All -> le immagini delle fasce sono sospese ('%1', '%2')").arg(loaded(3), loaded(5)));
        click(ui->radioMeshOne);  wait(400);
        check(loaded(3) == QLatin1String("14.png") && loaded(5) == QLatin1String("2.png"),
              QStringLiteral("ritorno a Mesh -> ogni fascia ritrova la sua immagine ('%1', '%2')").arg(loaded(3), loaded(5)));

        // Una procedurale che non campiona nulla toglie l'immagine dalla fascia.
        ui->spinMeshSel->setValue(3);  wait(300);
        if (selectTexture(QStringLiteral("textures/Procedurals/Plasma.json"))) {
            wait(600);
            check(tagOf(part(3)).isEmpty() && loaded(3).isEmpty() && !logicOf(part(3)).isEmpty(),
                  QStringLiteral("Plasma sulla fascia 3 -> l'immagine della fascia non c'e' piu' (tag '%1', '%2' in GPU)")
                      .arg(tagOf(part(3)), loaded(3)));
        }

        // Checkbox: spegne e riaccende la texture della fascia 5 con la sua immagine.
        ui->spinMeshSel->setValue(5);  wait(300);
        click(ui->chkBoxTexture);  wait(300);
        check(part(5) && !part(5)->effectiveTextureEnabledMulti() && tagOf(part(5)) == QLatin1String("2.png"),
              QStringLiteral("checkbox spento sulla fascia 5 -> texture spenta, immagine conservata"));
        click(ui->chkBoxTexture);  wait(400);
        check(part(5) && part(5)->effectiveTextureEnabledMulti() && tagOf(part(5)) == QLatin1String("2.png")
                  && loaded(5) == QLatin1String("2.png"),
              QStringLiteral("checkbox riacceso sulla fascia 5 -> di nuovo la sua immagine ('%1' in GPU)").arg(loaded(5)));

        // Fascia mai configurata, e senza immagine sulla superficie: uno script
        // di Animated Images non le da' un'immagine (campiona quella della
        // superficie, qui la scacchiera di ripiego).
        ui->spinMeshSel->setValue(16);  wait(300);
        if (selectTexture(QStringLiteral("textures/Procedurals/Animated Images/Still Image.json"))) {
            wait(600);
            check(tagOf(part(16)).isEmpty() && loaded(16).isEmpty(),
                  QStringLiteral("Still Image su una fascia senza immagine -> nessun tag: campiona l'immagine della superficie (tag '%1')")
                      .arg(tagOf(part(16))));
        }

        // Il record salvato con le due immagini, ricaricato: ogni fascia ritrova
        // la sua (il load passa dallo stesso percorso di un record della Library).
        if (!savedWithImages.meshParts.empty()) {
            m_discardOnPrompt = true;
            m_mw->applyMotionExample(savedWithImages);
            if (m_mw->m_audioController) m_mw->m_audioController->stopAll();
            wait(1800);
            m_discardOnPrompt = false;
            check(tagOf(part(3)) == QLatin1String("14.png") && loaded(3) == QLatin1String("14.png")
                      && tagOf(part(5)) == QLatin1String("2.png") && loaded(5) == QLatin1String("2.png"),
                  QStringLiteral("record salvato e ricaricato -> le fasce 3 e 5 ritrovano le loro immagini ('%1', '%2' in GPU)")
                      .arg(loaded(3), loaded(5)));
            check(part(3) && part(3)->effectiveTextureEnabledMulti() && part(5) && part(5)->effectiveTextureEnabledMulti(),
                  QStringLiteral("record salvato e ricaricato -> le due texture sono accese"));
            checkDirty(QStringLiteral("record salvato e ricaricato"), false, false, false);
        }
        if (!ui->radioMeshAll->isChecked()) click(ui->radioMeshAll);
    }

    // RECORD SALVATI PRIMA: il tag della fascia ripete l'immagine della
    // superficie (e in una fascia porta il percorso di un altro dispositivo).
    // Non si carica nulla due volte, e l'aspetto resta quello di prima.
    const QString oldRecord = QStringLiteral("records/Rotations/Parametric/Surfaces/Multi Meshes/Hopf Half Tori.json");
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Immagini sulle singole mesh: record salvato prima (%1) ==").arg(oldRecord));
    if (loadRecord(oldRecord)) {
        const QString surf = QFileInfo(gl->surfaceImagePath()).fileName();
        check(!surf.isEmpty(), QStringLiteral("load -> la superficie ha la sua immagine ('%1')").arg(surf));
        bool anyOwn = false, allSame = true, allReadable = true;
        int tagged = 0;
        const auto &parts = gl->getEngine()->getMeshParts();
        for (int k = 0; k < (int)parts.size(); ++k) {
            const QString path = GLWidget::imagePathInTextureCode(parts[k].textureCode);
            if (path.isEmpty()) continue;
            ++tagged;
            if (!gl->meshPartLoadedImagePath(k).isEmpty()) anyOwn = true;
            if (path != gl->surfaceImagePath()) allSame = false;
            if (!QFileInfo(path).isReadable()) allReadable = false;
        }
        check(tagged > 0 && allReadable,
              QStringLiteral("load -> i tag delle fasce (%1) puntano a file leggibili su questo dispositivo").arg(tagged));
        check(allSame && !anyOwn,
              QStringLiteral("load -> stesso file della superficie: nessuna immagine caricata due volte"));
    }

    // IMMAGINE DI UNA FASCIA NON TROVATA: stesso avviso di superficie e
    // sfondo, prima di toccare la scena; la fascia ripiega sull'immagine della
    // superficie. Prima nessun avviso.
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Immagine di una fascia non trovata (%1) ==").arg(QString::fromLatin1(kMultiMeshRecord)));
    {
        LibraryManager lm;
        LibraryItem item = lm.parseJson(m_root + QLatin1Char('/') + QString::fromLatin1(kMultiMeshRecord),
                                        LibraryType::Motion);
        const QString missing = QStringLiteral("/nonexistent/Missing Strip Image.png");
        if (!item.name.isEmpty() && !item.meshParts.empty()) {
            MeshPart &mp = item.meshParts[0];
            mp.textureCode = QStringLiteral("//IMG:") + missing + QLatin1Char('\n') + mp.textureCode;
            mp.hasCustomTexture = true;
            mp.textureEnabled = true;
            m_lastPopup.clear();
            const int popups = m_popupsClosed;
            m_mw->applyMotionExample(item);
            if (m_mw->m_audioController) m_mw->m_audioController->stopAll();
            wait(1500);
            check(m_popupsClosed == popups + 1 && m_lastPopup.contains(QLatin1String("was not found"))
                      && m_lastPopup.contains(missing),
                  QStringLiteral("load -> avviso col percorso della fascia (%1)").arg(m_lastPopup.simplified().left(160)));
        } else {
            check(false, QStringLiteral("record multi-mesh senza fasce"));
        }
    }
}

void ScenarioTest::collectShaderErrors()
{
    const QList<ShaderCompileLog::Entry> got = ShaderCompileLog::take();
    if (got.isEmpty()) return;
    QString section;
    for (int i = m_lines.size() - 1; i >= 0 && section.isEmpty(); --i)
        if (m_lines.at(i).startsWith(QLatin1String("=="))) section = m_lines.at(i);
    for (const ShaderCompileLog::Entry &e : got) {
        if (e.counts) m_shaderErrors.append(QStringLiteral("%1 (%2)").arg(e.text, section));
        else          m_shaderExcused.append(QStringLiteral("%1 (%2)  [non conta: %3]").arg(e.text, section, e.excuse));
    }
}

void ScenarioTest::finish()
{
    collectShaderErrors();
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Shader: nessuno che non compila (dal log) =="));
    for (const QString &x : m_shaderExcused) m_lines.append(QStringLiteral("        ") + x);
    check(m_shaderErrors.isEmpty(),
          m_shaderErrors.isEmpty()
              ? QStringLiteral("nessun errore di compilazione che conti")
              : QStringLiteral("errori di compilazione: ") + m_shaderErrors.join(QStringLiteral("; ")));

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Load e reset: nessun campo di testo scritto a segnali vivi =="));
    check(m_liveWritesDuringLoad.isEmpty(),
          m_liveWritesDuringLoad.isEmpty()
              ? QStringLiteral("nessun textChanged durante load e reset")
              : QStringLiteral("textChanged durante load e reset: ") + m_liveWritesDuringLoad.join(QStringLiteral("; ")));

    QStringList rep;
    rep << QStringLiteral("TEST DEGLI SCENARI D'USO")
        << QStringLiteral("radice: %1").arg(m_root)
        << QStringLiteral("esito: %1").arg(m_failures == 0 ? QStringLiteral("tutte le verifiche passate")
                                                           : QStringLiteral("%1 verifiche FALLITE").arg(m_failures))
        << QString() << m_lines;
    QFile f(m_outDir + QStringLiteral("/scenario-report.txt"));
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        f.write(rep.join(QLatin1Char('\n')).toUtf8() + '\n');
    qInfo().noquote() << "[scenariotest]" << rep.at(2) << "- report:" << f.fileName();
    QCoreApplication::exit(m_failures == 0 ? 0 : 1);
}

// CAMPO MESHES (pannello Multi Mesh): quante copie della superficie o della
// curva. Le equazioni le distinguono con `mesh`; una sezione //MESH_BEGIN sola
// e' il modello delle copie, piu' sezioni comandano da sole.
void ScenarioTest::runMeshCountScenarios()
{
    Ui::MainWindow *ui = m_mw->ui;
    GLWidget *gl = ui->glWidget;
    SurfaceEngine *eng = gl->getEngine();
    auto parts = [eng] { return (int)eng->getMeshParts().size(); };
    auto click = [this](QAbstractButton *b) { b->click(); wait(200); };
    auto setCount = [&](const QString &text) {
        typeInField(ui->lineMeshCount, text);
        pressEnter(ui->lineMeshCount);
        wait(400);
    };
    auto changedPct = [](const QImage &a0, const QImage &b0) {
        const QImage a = a0.convertToFormat(QImage::Format_RGB32), b = b0.convertToFormat(QImage::Format_RGB32);
        if (a.size() != b.size() || a.isNull()) return 100.0;
        qint64 diff = 0;
        for (int y = 0; y < a.height(); ++y) {
            const QRgb *pa = reinterpret_cast<const QRgb *>(a.constScanLine(y));
            const QRgb *pb = reinterpret_cast<const QRgb *>(b.constScanLine(y));
            for (int x = 0; x < a.width(); ++x)
                if (qAbs(qGray(pa[x]) - qGray(pb[x])) > 6) ++diff;
        }
        return 100.0 * double(diff) / double(a.width() * a.height());
    };
    const QString kTorus = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json");

    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Campo Meshes: copie dalle equazioni, dagli script, dai tubi =="));
    m_discardOnPrompt = true;
    ui->tabModeSelector->setCurrentIndex(0);  wait(1200);
    if (!loadSurface(kTorus)) { m_discardOnPrompt = false; return; }
    // Una superficie che non usa `mesh`: le copie sarebbero identiche e
    // sovrapposte (segnalato: wireframe della mesh 2 sopra il solido della 1).
    check(parts() <= 1 && ui->lineMeshCount->text() == QLatin1String("1") && !ui->lineMeshCount->isEnabled()
              && !ui->meshCountSlider->isEnabled() && !ui->meshCountSlider->toolTip().isEmpty(),
          QStringLiteral("superficie senza `mesh` -> Meshes 1, campo e slider spenti col motivo (campo '%1')")
              .arg(ui->lineMeshCount->text()));

    // Tori annidati: il raggio cresce con `mesh`.
    ui->lineX->setPlainText(QStringLiteral("(0.6 + 0.4*mesh + 0.15*cos(v))*cos(u)"));
    ui->lineY->setPlainText(QStringLiteral("(0.6 + 0.4*mesh + 0.15*cos(v))*sin(u)"));
    ui->lineZ->setPlainText(QStringLiteral("0.15*sin(v)"));
    wait(300);
    applyEquationEdit(ui->lineX);
    check(ui->lineMeshCount->isEnabled() && ui->meshCountSlider->isEnabled(),
          QStringLiteral("equazioni con `mesh` applicate -> campo e slider accesi"));
    const QImage one = gl->grabFramebuffer();
    setCount(QStringLiteral("3"));
    const QImage three = gl->grabFramebuffer();
    three.save(m_outDir + QStringLiteral("/meshes-tori-3.png"));
    const double d13 = changedPct(one, three);
    check(parts() == 3 && ui->meshCountSlider->value() == 3 && d13 > 1.0,
          QStringLiteral("Meshes 3 -> tre tori annidati (%1 parti, slider %2, immagine cambiata %3%, stato '%4', campo '%5', usabile %6)")
              .arg(parts()).arg(ui->meshCountSlider->value()).arg(d13, 0, 'f', 2)
              .arg(m_mw->m_scene.meshCount, ui->lineMeshCount->text(), onOff(m_mw->meshCountUsable())));
    ui->meshCountSlider->setValue(2);  wait(600);
    check(parts() == 2 && m_mw->m_scene.meshCount == QLatin1String("2") && ui->lineMeshCount->text() == QLatin1String("2"),
          QStringLiteral("slider a 2 -> due mesh, campo '%1'").arg(ui->lineMeshCount->text()));
    checkDirty(QStringLiteral("Meshes dallo slider"), true, false, false);

    // SAVE E RIAPERTURA.
    m_record = QStringLiteral("meshes");
    const LibraryItem saved = captureSave();
    check(saved.meshCount == QLatin1String("2"), QStringLiteral("Save -> meshCount '%1'").arg(saved.meshCount));
    loadSurface(kTorus);
    check(parts() <= 1 && ui->lineMeshCount->text() == QLatin1String("1") && !ui->meshCountSlider->isEnabled(),
          QStringLiteral("un'altra superficie -> Meshes di nuovo 1, slider spento"));
    m_mw->applyMotionExample(saved);  wait(1500);
    check(parts() == 2 && ui->lineMeshCount->text() == QLatin1String("2"),
          QStringLiteral("record riaperto -> due mesh (%1), campo '%2'").arg(parts()).arg(ui->lineMeshCount->text()));

    // ESPRESSIONE CON UNA COSTANTE: il numero segue A.
    setCount(QStringLiteral("A"));
    setConstantByField(QStringLiteral("A"), QStringLiteral("3"));  wait(600);
    check(parts() == 3 && !ui->meshCountSlider->isEnabled() && ui->aSlider->isEnabled()
              && ui->meshCountSlider->value() == ui->meshCountSlider->minimum(),
          QStringLiteral("Meshes = A, A = 3 -> tre mesh, slider Meshes spento e a zero, slider A acceso (%1 parti, slider %2)")
              .arg(parts()).arg(ui->meshCountSlider->value()));
    setConstantByField(QStringLiteral("A"), QStringLiteral("2"));  wait(600);
    check(parts() == 2, QStringLiteral("A = 2 -> due mesh (%1)").arg(parts()));
    setCount(QStringLiteral("4"));

    // SCRIPT CON UNA SEZIONE: e' il modello delle copie (dominio e passi suoi).
    setScriptMode(MainWindow::ScriptModeSurface);
    ui->txtScriptEditor->setPlainText(QStringLiteral(
        "//MESH_BEGIN\nu: 0, PI, 60\nv: 0, TAU, 30\n//MESH_END\n"
        "float R = 0.6 + 0.4*mesh;\n"
        "return vec4((R + 0.15*cos(v))*cos(u), (R + 0.15*cos(v))*sin(u), 0.15*sin(v), 0.0);\n"));
    wait(300);
    m_mw->onRunCurrentScript();  wait(1000);
    check(parts() == 4 && qAbs(eng->getMeshParts()[3].uMax - 3.14159265f) < 1e-3f,
          QStringLiteral("script con una sezione e Meshes 4 -> quattro copie della sezione (%1)").arg(parts()));
    // PIU' SEZIONI: comandano loro, il campo le mostra ed e' spento.
    ui->txtScriptEditor->setPlainText(QStringLiteral(
        "//MESH_BEGIN\nu: 0, TAU\nv: 0, TAU\n//MESH_END\n"
        "//MESH_BEGIN\nu: 0, TAU\nv: 0, TAU\n//MESH_END\n"
        "//MESH_BEGIN\nu: 0, TAU\nv: 0, TAU\n//MESH_END\n"
        "float R = 0.6 + 0.4*mesh;\n"
        "return vec4((R + 0.15*cos(v))*cos(u), (R + 0.15*cos(v))*sin(u), 0.15*sin(v), 0.0);\n"));
    wait(300);
    m_mw->onRunCurrentScript();  wait(1000);
    check(parts() == 3 && !ui->lineMeshCount->isEnabled() && ui->lineMeshCount->text() == QLatin1String("3")
              && m_mw->m_scene.meshCount == QLatin1String("4"),
          QStringLiteral("script con tre sezioni -> tre mesh, campo spento che mostra '%1' (stato '%2')")
              .arg(ui->lineMeshCount->text(), m_mw->m_scene.meshCount));

    // SOLID CURVE: una curva per copia, ognuna con la sua sezione.
    emit ui->subTabParametric->tabBar()->tabBarClicked(1);
    ui->subTabParametric->setCurrentIndex(1);
    wait(1500);
    ui->lineTubeX->setPlainText(QStringLiteral("cos(u)"));
    ui->lineTubeY->setPlainText(QStringLiteral("sin(u)*cos(mesh*2.0943951)"));
    ui->lineTubeZ->setPlainText(QStringLiteral("sin(u)*sin(mesh*2.0943951)"));
    wait(300);
    applyEquationEdit(ui->lineTubeX);
    setCount(QStringLiteral("3"));
    const auto &copies = eng->tubeCopies();
    const QVector3D normals[3] = { QVector3D(0.0f, 0.0f, 1.0f), QVector3D(0.0f, -0.8660254f, -0.5f),
                                   QVector3D(0.0f, 0.8660254f, -0.5f) };
    bool refsOk = copies.size() == 3;
    for (int k = 0; refsOk && k < 3; ++k)
        refsOk = qAbs(QVector3D::dotProduct(copies[k].reference, normals[k])) > 0.99f;
    check(m_mw->tubesShown() && parts() == 3 && refsOk,
          QStringLiteral("Solid Curve con mesh e Meshes 3 -> tre tubi, ognuno con la sua sezione (%1 parti, %2 copie)")
              .arg(parts()).arg(copies.size()));
    gl->grabFramebuffer().save(m_outDir + QStringLiteral("/meshes-curves-3.png"));

    // RISERVA DEGLI ASPETTI: Hopf Tori Mesh Colors ha 9 colori e 5 tori a
    // schermo. Alzando a 9 il nono toro prende il suo colore dal file;
    // riabbassando, il Save scrive ancora tutti e 9 i colori.
    {
        const QString kHopf = QStringLiteral("surfaces/Parametric/Surfaces/Multi Meshes/S3/Hopf Tori Mesh Colors.json");
        LibraryManager lm;
        const LibraryItem file = lm.parseJson(m_root + QLatin1Char('/') + kHopf, LibraryType::Surface);
        if (loadSurface(kHopf) && file.meshParts.size() >= 9) {
            check(parts() == 5 && ui->lineMeshCount->text() == QLatin1String("5"),
                  QStringLiteral("Hopf Tori Mesh Colors -> cinque tori dal campo Meshes (%1)").arg(parts()));
            ui->meshCountSlider->setValue(9);  wait(800);
            const MeshPart &p8 = eng->getMeshParts().back();
            const MeshPart &f8 = file.meshParts[8];
            check(parts() == 9 && qAbs(p8.colorR - f8.colorR) < 1e-4f && qAbs(p8.colorG - f8.colorG) < 1e-4f
                      && qAbs(p8.colorB - f8.colorB) < 1e-4f,
                  QStringLiteral("Meshes a 9 -> il nono toro col suo colore del file (%1 parti)").arg(parts()));
            ui->meshCountSlider->setValue(3);  wait(800);
            const LibraryItem saved = captureSave();
            check(parts() == 3 && saved.meshParts.size() >= 9
                      && qAbs(saved.meshParts[8].colorR - f8.colorR) < 1e-4f,
                  QStringLiteral("Meshes a 3 -> il Save scrive ancora %1 aspetti").arg(saved.meshParts.size()));
        }
    }

    // AMBITO ALL SOPRA MESH CHE EREDITANO: Calabi-Yau non porta aspetto
    // per-mesh, quindi ogni parte segue trasparenza e colore globali, che sono
    // proprio cio' che "All" modifica. Cambiati da All, tornando su Mesh le
    // mesh devono essere come prima (segnalato: opaca, trasparente da All,
    // ritorno su Mesh -> tutte trasparenti).
    {
        const QString kCalabi = QStringLiteral("surfaces/Parametric/Surfaces/Multi Meshes/R4/Calabi-Yau.json");
        if (loadSurface(kCalabi) && parts() > 1) {
            if (m_mw->editingBackground()) click(ui->radioSurface);
            if (!ui->radioMeshAll->isChecked()) click(ui->radioMeshAll);
            const float alpha0 = gl->globalAlpha();
            float r0, g0, b0;
            gl->globalColor(r0, g0, b0);
            ui->alphaSlider->setValue(40);  wait(300);
            ui->sliderR->setValue(r0 > 0.5f ? 20 : 230);  wait(300);
            const bool allChanged = qAbs(gl->globalAlpha() - 0.40f) < 1e-3f;
            click(ui->radioMeshOne);  wait(300);
            int alphaMoved = 0, colorMoved = 0;
            for (const MeshPart &p : eng->getMeshParts()) {
                const float a = p.alpha >= 0.0f ? p.alpha : gl->globalAlpha();
                float r = p.colorR;
                if (!p.hasCustomColor()) { float g, b; gl->globalColor(r, g, b); }
                if (qAbs(a - alpha0) > 1e-3f) ++alphaMoved;
                if (qAbs(r - r0) > 1e-3f) ++colorMoved;
            }
            check(allChanged && alphaMoved == 0 && colorMoved == 0,
                  QStringLiteral("Calabi-Yau: trasparenza e rosso cambiati da All, ritorno su Mesh -> "
                                 "mesh come prima (%1 alpha e %2 colori spostati su %3)")
                      .arg(alphaMoved).arg(colorMoved).arg(parts()));
            click(ui->radioMeshAll);  wait(300);
            check(qAbs(gl->globalAlpha() - 0.40f) < 1e-3f,
                  QStringLiteral("Calabi-Yau: di nuovo All -> la trasparenza di All c'e' ancora (%1)")
                      .arg(gl->globalAlpha()));
        }
        // Wireframe scelto da All su mesh TRASPARENTI che ereditano: il reset
        // dell'alpha a 1 del wireframe gira sotto bypass. La trasparenza
        // ereditata si mette come la metterebbe un preset (bypass acceso).
        if (loadSurface(kCalabi) && parts() > 1) {
            if (!ui->radioMeshAll->isChecked()) click(ui->radioMeshAll);
            gl->setMeshAppearanceBypass(true);
            gl->setAlpha(0.5f);
            gl->setMeshAppearanceBypass(false);
            click(ui->radioWF);  wait(300);
            click(ui->radioMeshOne);  wait(300);
            int alphaMoved = 0;
            for (const MeshPart &p : eng->getMeshParts())
                if (qAbs((p.alpha >= 0.0f ? p.alpha : gl->globalAlpha()) - 0.5f) > 1e-3f) ++alphaMoved;
            check(alphaMoved == 0 && gl->activeMeshEffectiveRenderMode() != 2,
                  QStringLiteral("Calabi-Yau trasparente: wireframe da All, ritorno su Mesh -> "
                                 "mesh solide e ancora trasparenti (%1 alpha spostati su %2, modalita' %3)")
                      .arg(alphaMoved).arg(parts()).arg(gl->activeMeshEffectiveRenderMode()));
        }
    }

    // I PRESET MULTI-MESH DA EQUAZIONI della libreria: niente popup, tante mesh
    // quante ne dice il campo Meshes. Un'immagine ciascuno nel report.
    // Sono i preset dove il numero lo decide il campo: Meshes > 1 e al piu'
    // una sezione //MESH_BEGIN (con piu' sezioni comandano loro). I tubi hanno
    // il loro giro.
    {
        const QStringList rels = presetsWhere([](const LibraryItem &item, bool) {
            const QString count = item.meshCount.trimmed();
            return !item.isImplicitMode && !item.isTube && !count.isEmpty() && count != QLatin1String("1")
                   && item.scriptCode.count(QStringLiteral("//MESH_BEGIN")) <= 1;
        });
        check(!rels.isEmpty(), QStringLiteral("la libreria ha preset col campo Meshes (%1)").arg(rels.size()));
        QDir().mkpath(m_outDir + QStringLiteral("/meshes"));
        for (const QString &rel : rels) {
            const int popups = m_popupsClosed;
            const bool isRecord = rel.startsWith(QLatin1String("records/"));
            if (!(isRecord ? loadRecord(rel) : loadSurface(rel))) continue;
            wait(400);
            const int expected = m_mw->meshCountValue();
            check(m_popupsClosed == popups && parts() == expected && expected > 1,
                  QStringLiteral("%1 -> %2 mesh dal campo Meshes '%3' (%4 a schermo)")
                      .arg(rel).arg(expected).arg(m_mw->m_scene.meshCount).arg(parts()));
            QString png = rel;
            png.replace(QLatin1Char('/'), QLatin1Char('_')).replace(QStringLiteral(".json"), QStringLiteral(".png"));
            gl->grabFramebuffer().save(m_outDir + QStringLiteral("/meshes/") + png);
            if (m_mw->isAnythingMoving()) m_mw->performMasterStop();
        }
    }

    // TEXTURE GLOBALE (chiesta dall'utente il 10-18): su una multimesh in
    // ambito All la texture e' una sola su tutta la figura (triplanare), non
    // una copia sulle coordinate di ogni parte; in Mesh e sulle superfici a
    // mesh singola resta sulle coordinate. L'immagine resta nel report
    // (meshes/global-texture-*.png), da guardare.
    for (const QString &rel : { QStringLiteral("surfaces/Parametric/Surfaces/Multi Meshes/R4/Calabi-Yau.json"),
                                QStringLiteral("surfaces/Parametric/Surfaces/Multi Meshes/Torus Necklace.json") }) {
        if (!loadSurface(rel)) continue;
        click(ui->radioMeshAll);
        if (!ui->chkBoxTexture->isChecked()) { ui->chkBoxTexture->click();  wait(600); }
        const QString name = QFileInfo(rel).baseName();
        const bool all = gl->globalTextureActive();
        QDir().mkpath(m_outDir + QStringLiteral("/meshes"));
        gl->grabFramebuffer().save(m_outDir + QStringLiteral("/meshes/global-texture-") + name + QStringLiteral(".png"));
        click(ui->radioMeshOne);
        const bool one = gl->globalTextureActive();
        click(ui->radioMeshAll);
        check(parts() > 1 && all && !one && gl->globalTextureActive(),
              QStringLiteral("%1 (%2 mesh) con texture -> globale in All, sulle coordinate in Mesh, di nuovo globale in All")
                  .arg(name).arg(parts()));
    }
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) {
        if (!ui->chkBoxTexture->isChecked()) { ui->chkBoxTexture->click();  wait(600); }
        check(parts() == 1 && !gl->globalTextureActive(),
              QStringLiteral("toro (una mesh) con texture -> sulle coordinate u/v, non globale"));
    }

    // WIREFRAME SEMPRE OPACO. In wireframe la trasparenza e' spenta, ma l'alpha
    // abbassato prima in modalita' solida passava alle linee (segnalato: alpha 0
    // in solido, poi Wireframe -> il wireframe non appare). Il caso era quello
    // per-mesh: l'azzeramento di updateRenderState scatta solo col wireframe
    // GLOBALE. Il fotogramma del wireframe dopo alpha 0 deve essere quello del
    // wireframe con la superficie opaca.
    {
        struct WireCase { const char *rel; bool perMesh; };
        for (const WireCase &wc : { WireCase{ "surfaces/Parametric/Surfaces/Equations/R3/Torus.json", false },
                                    WireCase{ "surfaces/Parametric/Surfaces/Multi Meshes/R4/Calabi-Yau.json", false },
                                    WireCase{ "surfaces/Parametric/Surfaces/Multi Meshes/R4/Calabi-Yau.json", true },
                                    WireCase{ "surfaces/Parametric/Solid Curves/Multi Curves/Trefoil Trio.json", true } }) {
            if (!loadSurface(QString::fromLatin1(wc.rel))) continue;
            if (m_mw->editingBackground()) click(ui->radioSurface);
            if (parts() > 1) click(wc.perMesh ? ui->radioMeshOne : ui->radioMeshAll);
            const QString label = QStringLiteral("%1 (%2)").arg(QFileInfo(QString::fromLatin1(wc.rel)).baseName(),
                parts() <= 1 ? QStringLiteral("una mesh") : wc.perMesh ? QStringLiteral("Mesh") : QStringLiteral("All"));
            // Riferimento dopo lo STESSO giro solido -> wireframe: sui tubi il
            // ritorno al solido ricostruisce le sezioni e i contorni si spostano
            // di un soffio (falci lungo i bordi, nulla a che fare con l'alpha).
            click(ui->radioWF);  wait(500);
            const QImage firstWire = gl->grabFramebuffer();
            click(ui->radioBasic);  wait(300);
            click(ui->radioWF);  wait(500);
            const QImage opaqueWire = gl->grabFramebuffer();
            click(ui->radioBasic);  wait(300);
            ui->alphaSlider->setValue(0);  wait(300);
            click(ui->radioWF);  wait(500);
            const QImage afterAlpha0 = gl->grabFramebuffer();
            const double pct = changedPct(opaqueWire, afterAlpha0);
            qInfo().noquote() << QStringLiteral("[scenariotest] info     %1: due giri senza alpha, %2% pixel diversi")
                                     .arg(label).arg(changedPct(firstWire, opaqueWire), 0, 'f', 2);
            QDir().mkpath(m_outDir + QStringLiteral("/meshes"));
            const QString shot = m_outDir + QStringLiteral("/meshes/wire-alpha-") + label.simplified().replace(QLatin1Char(' '), QLatin1Char('-'));
            opaqueWire.save(shot + QStringLiteral("-opaque.png"));
            afterAlpha0.save(shot + QStringLiteral("-alpha0.png"));
            // Il fotogramma e' deterministico (0.00% nei casi giusti): soglia
            // stretta, o una sola mesh piccola sparita (Calabi-Yau: 0.12%)
            // passerebbe inosservata.
            check(pct < 0.02, QStringLiteral("%1: alpha 0 in solido, poi Wireframe -> wireframe come da opaco (%2% pixel diversi)")
                                 .arg(label).arg(pct, 0, 'f', 2));
            ui->alphaSlider->setValue(100);  wait(200);
        }
    }

    // LUCE ATTRAVERSO IL WIREFRAME. In wireframe lo slider Light e' spento (il
    // ramo wireframe dello shader non usa la luce), ma il valore resta: tornando
    // su Basic/Phong deve essere quello scelto prima (segnalato: tornava a 100%,
    // il default, perche' updateRenderState lo azzerava insieme all'alpha).
    if (loadSurface(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"))) {
        if (m_mw->editingBackground()) click(ui->radioSurface);
        for (QAbstractButton *solid : { static_cast<QAbstractButton *>(ui->radioBasic),
                                        static_cast<QAbstractButton *>(ui->radioPhong) }) {
            click(solid);  wait(200);
            ui->lightSlider->setValue(60);  wait(200);
            click(ui->radioWF);  wait(300);
            const int inWire = ui->lightSlider->value();
            click(solid);  wait(300);
            const float engine = gl->globalLightIntensity();
            check(inWire == 60 && ui->lightSlider->value() == 60 && qAbs(engine - 0.6f) < 1e-4f,
                  QStringLiteral("Light 60% in %1, poi Wireframe (slider %2) e di nuovo %1 -> slider %3, motore %4")
                      .arg(solid->text()).arg(inWire).arg(ui->lightSlider->value()).arg(engine));
        }
        ui->lightSlider->setValue(100);  wait(200);
    }

    // RAY MARCHING: niente copie.
    ui->tabModeSelector->setCurrentIndex(1);  wait(1500);
    check(!ui->lineMeshCount->isEnabled(), QStringLiteral("Ray Marching -> campo Meshes spento"));
    ui->tabModeSelector->setCurrentIndex(0);  wait(1500);
    pressNew();
    check(m_mw->m_scene.meshCount == QLatin1String("1") && ui->lineMeshCount->text() == QLatin1String("1"),
          QStringLiteral("NEW -> Meshes 1 (campo '%1')").arg(ui->lineMeshCount->text()));
    m_discardOnPrompt = false;
}
