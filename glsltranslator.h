#ifndef GLSLTRANSLATOR_H
#define GLSLTRANSLATOR_H

#include <QByteArray>
#include <QString>

class GlslTranslator
{
public:
    // La funzione principale che richiamerai dal tuo codice
    static QString translateEquation(const QString& mathInput);

    // Il sorgente GLSL intero, pronto per il baker, coi resti e i quozienti interi
    // esatti: mod(x, y) sempre sotto y, e floor(x / y) che non perde un'unita'. Una
    // GPU che divide moltiplicando per il reciproco (AMD, OpenGL) trova 3 / 3 appena
    // sotto 1: mod(3.0, 3.0) dava 3 e floor(3.0 / 3.0) dava 0, e in uno script che
    // conta righe e colonne una fila di pezzi finiva fuori posto (segnalato
    // dall'utente, 2026-12-26: Corridor Maze con la camera fuori dal tubo e macchie
    // nel gas; Calabi-Yau senza una falda). Passano da qui tutti i punti che
    // compilano script: un baker nuovo che ne riceve va aggiunto. I numeri di riga
    // degli errori restano quelli del sorgente.
    static QByteArray withExactDivision(const QByteArray &source);

private:
    // Funzioni helper interne
    static QString fixIntegersToFloats(QString expr);
    static QString convertPowersToPowFunction(const QString& expr);
    static QString convertModuloToModFunction(QString expr);
};

#endif // GLSLTRANSLATOR_H
