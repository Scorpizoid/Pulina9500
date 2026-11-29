// PulinaHistory.cpp
// #pulina's history from chat.pulina.fi/backlog: runs PulinaTls.exe, which fetches it
// over TLS 1.2 with BearSSL and writes the body to history.json next to the app, then
// hands that to the observer (the view, which merges it with pu_history).
//
// BearSSL is in an EXE because the SDK's GCC 2.9 makes writable data of its const
// tables of function pointers, and petran refuses an app DLL with any.

#include <coemain.h>
#include <f32file.h>

#include "Pulina.h"

_LIT(KExeName, "PulinaTls.exe");
_LIT(KReqName, "history.req");
_LIT(KOutName, "history.json");
_LIT(KLogName, "history.log");
const TInt KHistoryTimeoutUs = 120000000;   // the EXE gives each network step 30 s
const TInt KHistoryMax = 160 * 1024;

CPulinaHistory* CPulinaHistory::NewL(MHistoryObserver& aObserver, const TDesC& aAppDir)
    {
    CPulinaHistory* self = new(ELeave) CPulinaHistory(aObserver);
    CleanupStack::PushL(self);
    self->ConstructL(aAppDir);
    CleanupStack::Pop(self);
    return self;
    }

CPulinaHistory::CPulinaHistory(MHistoryObserver& aObserver)
    : CActive(EPriorityStandard), iObserver(aObserver)
    {
    CActiveScheduler::Add(this);
    }

void CPulinaHistory::ConstructL(const TDesC& aAppDir)
    {
    iTimer = CPeriodic::NewL(CActive::EPriorityStandard);
    iExe = aAppDir;
    iExe.Append(KExeName);
    iOut = aAppDir;
    iOut.Append(KOutName);
    iReq = aAppDir;
    iReq.Append(KReqName);
    iLog = aAppDir;
    iLog.Append(KLogName);
    }

// The last line of history.log, where PulinaTls.exe stopped: "dns -5120"
static void LastLogLine(const TDesC& aLog, TDes& aLine)
    {
    aLine.Zero();
    RFile file;
    if (file.Open(CCoeEnv::Static()->FsSession(), aLog, EFileRead) != KErrNone)
        return;
    TBuf8<512> tail;
    TInt size = 0;
    file.Size(size);
    TInt pos = Max(0, size - tail.MaxLength());
    file.Seek(ESeekStart, pos);
    file.Read(tail);
    file.Close();
    while (tail.Length() > 0 && (tail[tail.Length() - 1] == '\n' || tail[tail.Length() - 1] == '\r'))
        tail.SetLength(tail.Length() - 1);
    TInt nl = tail.LocateReverse('\n');
    aLine.Copy(tail.Mid(nl + 1).Left(aLine.MaxLength()));
    }

CPulinaHistory::~CPulinaHistory()
    {
    Stop();
    delete iTimer;
    }

// What to fetch goes in history.req, not on the command line: the 7.0s loader parses
// the command line as a file name, and "/backlog?limit=300" panicked its LoaderThread
// (FSCLIENT panic 25, TParsePtrC), which took process starting down with it (-15)
void CPulinaHistory::StartL(TUint32 aIap, const TDesC8& aPath, const TDesC8& aSeed)
    {
    if (iRunning)
        return;
    RFs& fs = CCoeEnv::Static()->FsSession();
    fs.Delete(iOut);
    TBuf8<320> req;
    req.Append(_L8("iap="));
    req.AppendNum((TUint)aIap, EDecimal);
    req.Append(_L8("\r\npath="));
    req.Append(aPath.Left(160));
    req.Append(_L8("\r\nseed="));
    for (TInt k = 0; k < aSeed.Length() && k < 64; k++)
        req.AppendNumFixedWidth(aSeed[k], EHex, 2);
    req.Append(_L8("\r\n"));
    RFile file;
    User::LeaveIfError(file.Replace(fs, iReq, EFileWrite));
    TInt err = file.Write(req);
    file.Close();
    User::LeaveIfError(err);
    User::LeaveIfError(iProcess.Create(iExe, KNullDesC));
    iProcess.Logon(iStatus);
    iProcess.Resume();
    iRunning = ETrue;
    SetActive();
    iTimer->Cancel();
    iTimer->Start(KHistoryTimeoutUs, KHistoryTimeoutUs, TCallBack(Timeout, this));
    }

// Quietly, without telling the observer (the app closes, or the link went)
void CPulinaHistory::Stop()
    {
    Cancel();
    if (iTimer)
        iTimer->Cancel();
    }

void CPulinaHistory::RunL()
    {
    iTimer->Cancel();
    iRunning = EFalse;
    TInt reason = iStatus.Int();
    if (iProcess.ExitType() == EExitPanic)
        reason = KErrDied;
    iProcess.Close();
    TBuf<40> step;
    LastLogLine(iLog, step);
    if (reason != KErrNone)
        {
        iObserver.HistoryFailedL(reason, step);
        return;
        }
    RFs& fs = CCoeEnv::Static()->FsSession();
    RFile file;
    TInt err = file.Open(fs, iOut, EFileRead);
    if (err != KErrNone)
        {
        iObserver.HistoryFailedL(err, step);
        return;
        }
    TInt size = 0;
    file.Size(size);
    HBufC8* body = HBufC8::New(Min(size, KHistoryMax));
    if (!body)
        {
        file.Close();
        iObserver.HistoryFailedL(KErrNoMemory, KNullDesC);
        return;
        }
    TPtr8 b = body->Des();
    err = file.Read(b);
    file.Close();
    fs.Delete(iOut);
    if (err == KErrNone)
        {
        TRAP(err, iObserver.HistoryDoneL(*body));
        }
    else
        iObserver.HistoryFailedL(err, KNullDesC);
    delete body;
    }

TInt CPulinaHistory::RunError(TInt /*aError*/)
    {
    return KErrNone;    // the observer's own trouble: nothing to tidy here
    }

void CPulinaHistory::DoCancel()
    {
    iProcess.LogonCancel(iStatus);
    iProcess.Kill(KErrCancel);
    iProcess.Close();
    iRunning = EFalse;
    }

TInt CPulinaHistory::Timeout(TAny* aSelf)
    {
    CPulinaHistory* self = (CPulinaHistory*)aSelf;
    self->Stop();
    TBuf<40> step;
    LastLogLine(self->iLog, step);
    TRAPD(ignore, self->iObserver.HistoryFailedL(KErrTimedOut, step));
    (void)ignore;
    return 0;
    }
