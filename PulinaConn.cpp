// PulinaConn.cpp
// The link to QuakeNet: access point, name lookup, plain TCP, IRC lines out.
// The same shape as Signal's SignalConn.cpp (which works on the 9500), without
// its handshake and encryption: IRC on port 6667 is plain text.

#include "Pulina.h"

const TInt KTickUs = 15000000;          // housekeeping every 15 s
const TInt KMaxRetryTicks = 8;          // retry at most every 2 min
const TInt KSendNowUs = 2000000;        // SendNow waits this long at most

// ===========================================================================
// CPulinaWriter
// ===========================================================================

CPulinaWriter::CPulinaWriter(RSocket& aSocket)
    : CActive(EPriorityStandard), iSocket(aSocket)
    {
    CActiveScheduler::Add(this);
    }

CPulinaWriter::~CPulinaWriter()
    {
    Reset();
    iQueue.Close();
    }

void CPulinaWriter::QueueL(HBufC8* aData)
    {
    TInt err = iQueue.Append(aData);
    if (err != KErrNone)
        {
        delete aData;
        User::Leave(err);
        }
    if (!IsActive())
        Next();
    }

void CPulinaWriter::Reset()
    {
    Cancel();
    iQueue.ResetAndDestroy();
    }

void CPulinaWriter::Next()
    {
    if (iQueue.Count() == 0)
        return;
    iSocket.Write(*iQueue[0], iStatus);
    SetActive();
    }

void CPulinaWriter::RunL()
    {
    if (iStatus.Int() != KErrNone)
        {
        // The socket is gone; the pending read fails too and CPulinaConn reconnects
        iQueue.ResetAndDestroy();
        return;
        }
    delete iQueue[0];
    iQueue.Remove(0);
    Next();
    }

void CPulinaWriter::DoCancel()
    {
    iSocket.CancelWrite();
    }

// ===========================================================================
// CPulinaConn
// ===========================================================================

CPulinaConn* CPulinaConn::NewL(MConnObserver& aObserver)
    {
    CPulinaConn* self = new(ELeave) CPulinaConn(aObserver);
    CleanupStack::PushL(self);
    self->ConstructL();
    CleanupStack::Pop(self);
    return self;
    }

CPulinaConn::CPulinaConn(MConnObserver& aObserver)
    : CActive(EPriorityStandard), iObserver(aObserver), iRetryDelay(1)
    {
    CActiveScheduler::Add(this);
    }

void CPulinaConn::ConstructL()
    {
    User::LeaveIfError(iSs.Connect());
    iWriter = new(ELeave) CPulinaWriter(iSocket);
    iTimer = CPeriodic::NewL(CActive::EPriorityStandard);
    iTimer->Start(KTickUs, KTickUs, TCallBack(Tick, this));
    }

CPulinaConn::~CPulinaConn()
    {
    Cancel();
    if (iTimer)
        iTimer->Cancel();
    delete iTimer;
    delete iWriter;
    CloseSocket();
    if (iConnOpen)
        iConn.Close();
    iSs.Close();
    delete iHost;
    }

void CPulinaConn::SetServerL(const TDesC& aHost, TInt aPort)
    {
    HBufC* host = aHost.AllocL();
    delete iHost;
    iHost = host;
    iPort = aPort;
    }

void CPulinaConn::SetState(TConnState aState, TInt aError)
    {
    iState = aState;
    TRAPD(ignore, iObserver.ConnStateL(aState, aError));   // no TRAP_IGNORE in 7.0s
    (void)ignore;
    }

// Starts from scratch. The "Yhdist\xE4 uudelleen" menu item uses this too, and then
// the access point is asked for again.
void CPulinaConn::StartL()
    {
    if (!iHost)
        return;
    iWriter->Reset();
    Cancel();
    CloseSocket();
    if (iState != EConnWaiting && iConnOpen)
        {
        iConn.Close();
        iConnOpen = EFalse;
        }
    iState = EConnStarting;
    if (!iConnOpen)
        {
        // Always show the access point list (WLAN / GPRS): a default access point
        // gave KErrNotReady (-18) in Signal
        User::LeaveIfError(iConn.Open(iSs));
        iConnOpen = ETrue;
        iPref.SetDialogPreference(ECommDbDialogPrefPrompt);
        iPref.SetDirection(ECommDbConnectionDirectionOutgoing);
        iConn.Start(iPref, iStatus);
        }
    else
        iConn.Start(iStatus);   // the access point is still up
    SetActive();
    SetState(EConnStarting);
    }

void CPulinaConn::Stop()
    {
    iWriter->Reset();
    Cancel();
    CloseSocket();
    if (iConnOpen)
        {
        iConn.Close();
        iConnOpen = EFalse;
        }
    SetState(EConnIdle);
    }

void CPulinaConn::Restart(TInt aError)
    {
    if (iState == EConnOnline)
        Drop(aError);
    }

void CPulinaConn::CloseSocket()
    {
    if (iResolverOpen)
        {
        iResolver.Close();
        iResolverOpen = EFalse;
        }
    if (iSocketOpen)
        {
        iSocket.CancelAll();
        iSocket.Close();
        iSocketOpen = EFalse;
        }
    }

void CPulinaConn::Drop(TInt aError)
    {
    iWriter->Reset();
    Cancel();
    CloseSocket();
    if (iState == EConnStarting)
        {
        // The access point didn't come up (or the dialog was cancelled):
        // don't keep asking; the menu's reconnect tries again
        if (iConnOpen)
            {
            iConn.Close();
            iConnOpen = EFalse;
            }
        SetState(EConnIdle, aError);
        return;
        }
    iTicksToRetry = iRetryDelay;
    if (iRetryDelay < KMaxRetryTicks)
        iRetryDelay *= 2;
    SetState(EConnWaiting, aError);
    }

void CPulinaConn::ConnectSocketL()
    {
    iAddr.SetPort(iPort);
    User::LeaveIfError(iSocket.Open(iSs, KAfInet, KSockStream, KProtocolInetTcp, iConn));
    iSocketOpen = ETrue;
    iState = EConnConnecting;
    iSocket.Connect(iAddr, iStatus);
    SetActive();
    SetState(EConnConnecting);
    }

void CPulinaConn::Receive()
    {
    iChunk.Zero();
    iSocket.RecvOneOrMore(iChunk, 0, iStatus, iChunkLen);
    SetActive();
    }

void CPulinaConn::RunL()
    {
    TInt err = iStatus.Int();
    switch (iState)
        {
    case EConnStarting:
        if (err != KErrNone && err != KErrAlreadyExists)
            {
            Drop(err);
            return;
            }
        if (iAddr.Input(*iHost) == KErrNone)
            {
            ConnectSocketL();
            return;
            }
        User::LeaveIfError(iResolver.Open(iSs, KAfInet, KProtocolInetUdp, iConn));
        iResolverOpen = ETrue;
        iState = EConnResolving;
        iResolver.GetByName(*iHost, iNameEntry, iStatus);
        SetActive();
        SetState(EConnResolving);
        break;

    case EConnResolving:
        if (err != KErrNone)
            {
            Drop(err);
            return;
            }
        iAddr = TInetAddr::Cast(iNameEntry().iAddr);
        iResolver.Close();
        iResolverOpen = EFalse;
        ConnectSocketL();
        break;

    case EConnConnecting:
        if (err != KErrNone)
            {
            Drop(err);
            return;
            }
        iRetryDelay = 1;
        iState = EConnOnline;
        SetState(EConnOnline);      // the view sends NICK and USER
        if (iState == EConnOnline && !IsActive())
            Receive();
        break;

    case EConnOnline:
        if (err != KErrNone)
            {
            Drop(err);      // KErrEof when the server closes the connection
            return;
            }
        {
        TRAPD(viewErr, iObserver.ConnDataL(iChunk));   // a view problem mustn't drop the link
        (void)viewErr;
        }
        if (iState == EConnOnline && !IsActive())
            Receive();
        break;

    default:
        break;
        }
    }

void CPulinaConn::SendL(const TDesC8& aLine)
    {
    if (iState != EConnOnline)
        return;
    HBufC8* data = HBufC8::NewL(aLine.Length() + 2);
    data->Des().Copy(aLine);
    data->Des().Append(_L8("\r\n"));
    iWriter->QueueL(data);
    }

void CPulinaConn::SendNow(const TDesC8& aLine)
    {
    if (iState != EConnOnline)
        return;
    iWriter->Reset();
    TBuf8<520> data;
    data.Copy(aLine.Left(510));
    data.Append(_L8("\r\n"));
    TRequestStatus status, timer;
    RTimer t;
    if (t.CreateLocal() != KErrNone)
        return;
    iSocket.Write(data, status);
    t.After(timer, KSendNowUs);
    User::WaitForRequest(status, timer);
    if (status == KRequestPending)
        {
        iSocket.CancelWrite();
        User::WaitForRequest(status);
        }
    else
        {
        t.Cancel();
        User::WaitForRequest(timer);
        }
    t.Close();
    }

void CPulinaConn::DoCancel()
    {
    switch (iState)
        {
    case EConnStarting:
        iConn.Close();          // RConnection has no CancelStart; closing completes it
        iConnOpen = EFalse;
        break;
    case EConnResolving:
        iResolver.Cancel();
        break;
    case EConnConnecting:
        iSocket.CancelConnect();
        break;
    case EConnOnline:
        iSocket.CancelRecv();
        break;
    default:
        break;
        }
    }

TInt CPulinaConn::RunError(TInt aError)
    {
    Drop(aError);
    return KErrNone;
    }

TInt CPulinaConn::Tick(TAny* aSelf)
    {
    ((CPulinaConn*)aSelf)->DoTick();
    return 0;
    }

void CPulinaConn::DoTick()
    {
    if (iState == EConnOnline)
        {
        TRAPD(ignore, iObserver.ConnTickL());
        (void)ignore;
        }
    else if (iState == EConnWaiting)
        {
        if (--iTicksToRetry <= 0)
            {
            TRAPD(err, StartL());
            if (err != KErrNone)
                Drop(err);
            }
        }
    }
