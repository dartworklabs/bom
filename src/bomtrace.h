#ifndef BOMTRACE_H
#define BOMTRACE_H

// TEMPORARY (PR 16, the note missing after Resize… in the real macOS app): a trace line on stderr,
// "bom.trace <ms since the first line> <what>", in builds for manual testing only
// (QV_TEST_IDENTITY); nothing in other builds. To be removed once the cause is found.
#ifdef QV_TEST_IDENTITY
#  include <QDebug>
#  include <QElapsedTimer>

inline qint64 bomTraceClock()
{
    static QElapsedTimer clock;
    if (!clock.isValid())
        clock.start();
    return clock.elapsed();
}

#  define BOM_TRACE(what) \
      (qInfo().noquote().nospace() << "bom.trace " << bomTraceClock() << "ms " << what)
#else
#  define BOM_TRACE(what) \
      do {                \
      } while (false)
#endif

#endif // BOMTRACE_H
