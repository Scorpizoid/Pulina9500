// PulinaTls.cpp
// PulinaTls.exe fetches #pulina's history (chat.pulina.fi/backlog) for Pulina.app.
// It is an EXE because BearSSL's tables of function pointers are writable data to
// the SDK's GCC 2.9, and an app DLL can't have any ("Dll has initialised data");
// an EXE can, and has its own 32 KB stack for BearSSL's elliptic-curve maths.
//
// It is started with an empty command line: the 7.0s loader parses the command line
// as a file name, and "/backlog?limit=300" panicked its LoaderThread (FSCLIENT
// panic 25, from TParsePtrC; first try on the phone, 2026-11-21). What to do comes
// in history.req next to the EXE, written by the app:
//   iap=<the IRC link's access point, joined without asking; 0 = the default>
//   path=/backlog?limit=300
//   seed=<hex>
// The answer's body goes to history.json in the same folder, and each step to
// history.log, whose last line the app shows when the fetch fails. The exit reason
// says how it went: KErrNone, a Symbian error (< 0), BearSSL's (1-511) or PH_E_*.

#include <e32base.h>
#include <es_sock.h>
#include <in_sock.h>
#include <commdbconnpref.h>
#include <f32file.h>

#include "pulhttps.h"

_LIT(KHost, "chat.pulina.fi");
_LIT(KReqName, "history.req");
_LIT(KOutName, "history.json");
_LIT(KLogName, "history.log");
const TInt KPort = 443;
const TInt KBodyMax = 160 * 1024;       // 500 lines are about 60 KB
const TInt KStepUs = 30000000;          // one network step at most

// history.log: "step value" lines, opened and closed each time so that a crash
// still leaves what came before it
class TLog
    {
public:
    TLog(const TDesC& aPath) : iPath(aPath) {}
    void Line(const TDesC8& aStep, TInt aValue)
        {
        RFs fs;
        if (fs.Connect() != KErrNone)
            return;
        RFile file;
        TInt err = file.Open(fs, iPath, EFileWrite);
        if (err == KErrNotFound)
            err = file.Create(fs, iPath, EFileWrite);
        if (err == KErrNone)
            {
            TInt end = 0;
            file.Seek(ESeekEnd, end);
            TBuf8<96> line;
            line.Append(aStep.Left(80));
            line.Append(' ');
            line.AppendNum(aValue);
            line.Append(_L8("\r\n"));
            file.Write(line);
            file.Close();
            }
        fs.Close();
        }
private:
    const TDesC& iPath;
    };

// Waits for a request, at most KStepUs. On a timeout the caller's aGiveUp closes what
// the request runs on, which completes it.
class TGiveUp
    {
public:
    virtual void GiveUp() = 0;
    };

static TInt WaitFor(TRequestStatus& aStatus, RTimer& aTimer, TGiveUp& aGiveUp)
    {
    TRequestStatus timer;
    aTimer.After(timer, KStepUs);
    User::WaitForRequest(aStatus, timer);
    if (aStatus == KRequestPending)
        {
        aGiveUp.GiveUp();
        User::WaitForRequest(aStatus);
        return KErrTimedOut;
        }
    aTimer.Cancel();
    User::WaitForRequest(timer);
    return aStatus.Int();
    }

class TFetch : public TGiveUp
    {
public:
    TFetch() : iConnOpen(EFalse), iSocketOpen(EFalse), iResolverOpen(EFalse), iStep(0) {}
    void GiveUp()
        {
        if (iStep == 1 && iConnOpen)
            {
            iConn.Close();      // RConnection has no CancelStart; closing completes it
            iConnOpen = EFalse;
            }
        else if (iStep == 2 && iResolverOpen)
            iResolver.Cancel();
        else if (iSocketOpen)
            iSocket.CancelAll();
        }
    RSocketServ iSs;
    RConnection iConn;
    TBool iConnOpen;
    RSocket iSocket;
    TBool iSocketOpen;
    RHostResolver iResolver;
    TBool iResolverOpen;
    TInt iStep;
    };

// The whole fetch; the body is written to aOut
static TInt Fetch(TLog& aLog, TUint32 aIap, const TDesC& aOut, TDes8& aPath, const TDesC8& aSeed)
    {
    TFetch t;
    RTimer timer;
    TRequestStatus status;
    TInt err = t.iSs.Connect();
    if (err != KErrNone)
        {
        aLog.Line(_L8("esock"), err);
        return err;
        }
    err = timer.CreateLocal();
    if (err != KErrNone)
        {
        aLog.Line(_L8("timer"), err);
        t.iSs.Close();
        return err;
        }

    // The access point the app has up already: joined, not asked for again
    if (aIap && t.iConn.Open(t.iSs) == KErrNone)
        {
        t.iConnOpen = ETrue;
        TCommDbConnPref pref;
        pref.SetIapId(aIap);
        pref.SetDialogPreference(ECommDbDialogPrefDoNotPrompt);
        pref.SetDirection(ECommDbConnectionDirectionOutgoing);
        t.iStep = 1;
        t.iConn.Start(pref, status);
        err = WaitFor(status, timer, t);
        aLog.Line(_L8("iap-start"), err);
        if (err != KErrNone && err != KErrAlreadyExists && t.iConnOpen)
            {
            t.iConn.Close();
            t.iConnOpen = EFalse;
            }
        }

    TNameEntry entry;
    err = t.iConnOpen ? t.iResolver.Open(t.iSs, KAfInet, KProtocolInetUdp, t.iConn)
                      : t.iResolver.Open(t.iSs, KAfInet, KProtocolInetUdp);
    if (err == KErrNone)
        {
        t.iResolverOpen = ETrue;
        t.iStep = 2;
        t.iResolver.GetByName(KHost, entry, status);
        err = WaitFor(status, timer, t);
        t.iResolver.Close();
        t.iResolverOpen = EFalse;
        }
    aLog.Line(_L8("dns"), err);
    if (err == KErrNone)
        {
        TInetAddr addr = TInetAddr::Cast(entry().iAddr);
        addr.SetPort(KPort);
        err = t.iConnOpen ? t.iSocket.Open(t.iSs, KAfInet, KSockStream, KProtocolInetTcp, t.iConn)
                          : t.iSocket.Open(t.iSs, KAfInet, KSockStream, KProtocolInetTcp);
        if (err == KErrNone)
            {
            t.iSocketOpen = ETrue;
            t.iStep = 3;
            t.iSocket.Connect(addr, status);
            err = WaitFor(status, timer, t);
            }
        aLog.Line(_L8("tcp"), err);
        }

    ph_fetch* f = NULL;
    TUint8* body = NULL;
    if (err == KErrNone)
        {
        f = (ph_fetch*)User::Alloc(sizeof(ph_fetch));
        body = (TUint8*)User::Alloc(KBodyMax);
        if (!f || !body)
            {
            err = KErrNoMemory;
            aLog.Line(_L8("memory"), err);
            }
        }
    if (err == KErrNone)
        {
        // The certificates are checked against the phone's clock, in UTC
        TTime utc;
        utc.UniversalTime();
        TTime epoch(TDateTime(1970, EJanuary, 0, 0, 0, 0, 0));
        TTimeIntervalSeconds secs;
        utc.SecondsFrom(epoch, secs);
        TUint32 unix = (TUint32)secs.Int();
        ph_start(f, "chat.pulina.fi", (const char*)aPath.PtrZ(), "Pulina9500/1.1",
                 719528UL + unix / 86400, unix % 86400, aSeed.Ptr(), aSeed.Length(), body, KBodyMax);
        TInt rounds = 0;
        TUint32 started = User::TickCount();
        for (;;)
            {
            unsigned char* buf = NULL;
            size_t len = 0;
            TInt state = ph_next(f, &buf, &len);
            rounds++;
            if (state == PH_WANT_SEND)
                {
                TPtrC8 out(buf, (TInt)len);
                t.iSocket.Write(out, status);
                err = WaitFor(status, timer, t);
                if (err != KErrNone)
                    {
                    aLog.Line(_L8("tls-send"), err);
                    break;
                    }
                ph_sent(f, len);
                }
            else if (state == PH_WANT_RECV)
                {
                TPtr8 in(buf, 0, (TInt)len);
                TSockXfrLength got;
                t.iSocket.RecvOneOrMore(in, 0, status, got);
                err = WaitFor(status, timer, t);
                if (err == KErrEof)
                    ph_received(f, 0);      // the server closed: fine once the answer is whole
                else if (err != KErrNone)
                    {
                    aLog.Line(_L8("tls-recv"), err);
                    break;
                    }
                else
                    ph_received(f, (size_t)in.Length());
                err = KErrNone;
                }
            else if (state == PH_DONE)
                {
                aLog.Line(_L8("tls-ticks"), (TInt)(User::TickCount() - started));
                aLog.Line(_L8("http-bytes"), (TInt)f->body_len);
                RFs fs;
                err = fs.Connect();
                if (err == KErrNone)
                    {
                    RFile file;
                    err = file.Replace(fs, aOut, EFileWrite);
                    if (err == KErrNone)
                        {
                        err = file.Write(TPtrC8(body, (TInt)f->body_len));
                        file.Close();
                        }
                    fs.Close();
                    }
                aLog.Line(_L8("write"), err);
                break;
                }
            else
                {
                err = ph_error(f) ? ph_error(f) : KErrGeneral;
                aLog.Line(ph_status(f) ? _L8("http") : _L8("tls"), ph_status(f) ? ph_status(f) : err);
                break;
                }
            }
        }

    User::Free(body);
    User::Free(f);
    if (t.iSocketOpen)
        t.iSocket.Close();
    if (t.iConnOpen)
        t.iConn.Close();
    timer.Close();
    t.iSs.Close();
    return err;
    }

// history.req next to the EXE: iap=, path=, seed= (read, then deleted: it holds the seed)
static TInt Run()
    {
    // FileName() returns a temporary and TParsePtrC only points at what it is given,
    // so the name is kept in a variable while the parse is used (pointing at the
    // temporary gave a garbled folder and KErrBadName, -28, on the phone)
    RProcess me;
    TFileName self(me.FileName());
    TParsePtrC exe(self);
    TFileName req(exe.DriveAndPath());
    req.Append(KReqName);
    TFileName out(exe.DriveAndPath());
    out.Append(KOutName);
    TFileName logPath(exe.DriveAndPath());
    logPath.Append(KLogName);

    TBuf8<512> data;
    RFs fs;
    TInt err = fs.Connect();
    if (err != KErrNone)
        return err;
    fs.Delete(logPath);
    TLog log(logPath);
    log.Line(_L8("start"), 0);
    RFile file;
    err = file.Open(fs, req, EFileRead);
    if (err == KErrNone)
        {
        err = file.Read(data);
        file.Close();
        fs.Delete(req);
        }
    fs.Close();
    log.Line(_L8("req"), err);
    if (err != KErrNone)
        return err;

    TUint32 iap = 0;
    TBuf8<128> path;
    TBuf8<64> seed;
    TPtrC8 rest(data);
    while (rest.Length() > 0)
        {
        TInt nl = rest.Locate('\n');
        TPtrC8 line = nl >= 0 ? rest.Left(nl) : rest;
        rest.Set(nl >= 0 ? rest.Mid(nl + 1) : TPtrC8());
        if (line.Length() > 0 && line[line.Length() - 1] == '\r')
            line.Set(line.Left(line.Length() - 1));
        TInt eq = line.Locate('=');
        if (eq <= 0)
            continue;
        TPtrC8 name = line.Left(eq), value = line.Mid(eq + 1);
        if (name == _L8("iap"))
            {
            TLex8 lex(value);
            lex.Val(iap, EDecimal);
            }
        else if (name == _L8("path"))
            path = value.Left(path.MaxLength() - 1);
        else if (name == _L8("seed"))
            {
            for (TInt i = 0; i + 1 < value.Length() && seed.Length() < seed.MaxLength(); i += 2)
                {
                TLex8 hex(value.Mid(i, 2));
                TUint b = 0;
                if (hex.Val(b, EHex) == KErrNone)
                    seed.Append((TUint8)b);
                }
            }
        }
    log.Line(_L8("iap"), (TInt)iap);
    if (path.Length() == 0 || path[0] != '/')
        {
        log.Line(_L8("path"), KErrArgument);
        return KErrArgument;
        }

    // This process's own moment goes into the seed as well
    TTime now;
    now.UniversalTime();
    TInt64 t = now.Int64();
    TUint32 own[3];
    own[0] = t.Low();
    own[1] = t.High();
    own[2] = User::TickCount();
    if (seed.Length() + (TInt)sizeof(own) <= seed.MaxLength())
        seed.Append((const TUint8*)own, sizeof(own));
    err = Fetch(log, iap, out, path, seed);
    log.Line(_L8("exit"), err);
    return err;
    }

GLDEF_C TInt E32Main()
    {
    CTrapCleanup* cleanup = CTrapCleanup::New();
    TInt result = cleanup ? Run() : KErrNoMemory;
    delete cleanup;
    return result;
    }
