// Pulina.h
// Pulina - the #pulina IRC app (github.com/pulinairc/pulina-app) for the Nokia 9500
// (Series 80 v2.0). The phone talks IRC straight to QuakeNet; pulcore.c holds the
// IRC session and Pulina's own rules, this side the socket, drawing and keys.

#ifndef PULINA_H
#define PULINA_H

#include <eikapp.h>
#include <eikdoc.h>
#include <eikappui.h>
#include <coecntrl.h>
#include <es_sock.h>
#include <in_sock.h>
#include <commdbconnpref.h>

#include "pulcore.h"

class CEikEdwin;
class CFbsBitmap;
class CEikMenuPane;

const TUid KUidPulinaApp = { 0x01000A2A };     // must match UID3 in Pulina.mmp

// ===========================================================================
// Connection: RConnection + plain TCP to QuakeNet, one IRC line at a time out
// ===========================================================================

enum TConnState
    {
    EConnIdle,          // nothing going on (welcome screen, /quit, or the access point was refused)
    EConnStarting,      // bringing up the access point
    EConnResolving,
    EConnConnecting,
    EConnOnline,
    EConnWaiting        // lost; retrying after a pause
    };

class MConnObserver
    {
public:
    virtual void ConnStateL(TConnState aState, TInt aError) = 0;
    virtual void ConnDataL(const TDesC8& aData) = 0;
    virtual void ConnTickL() = 0;       // every 15 s
    };

class CPulinaWriter;

class CPulinaConn : public CActive
    {
public:
    static CPulinaConn* NewL(MConnObserver& aObserver);
    ~CPulinaConn();
    void SetServerL(const TDesC& aHost, TInt aPort);
    void StartL();                      // (re)connect now
    void Stop();                        // close, and stay closed until StartL
    void Restart(TInt aError);          // drop the link and retry after a pause
    void SendL(const TDesC8& aLine);    // one IRC line; CRLF is added here
    void SendNow(const TDesC8& aLine);  // the same, waiting for it to go (QUIT on exit)
    TConnState State() const { return iState; }
    RConnection& Connection() { return iConn; }     // its IAP goes to PulinaTls.exe


private:
    CPulinaConn(MConnObserver& aObserver);
    void ConstructL();
    void RunL();
    void DoCancel();
    TInt RunError(TInt aError);
    void SetState(TConnState aState, TInt aError = KErrNone);
    void Drop(TInt aError);
    void CloseSocket();
    void ConnectSocketL();
    void Receive();
    static TInt Tick(TAny* aSelf);
    void DoTick();

private:
    MConnObserver& iObserver;
    TConnState iState;
    RSocketServ iSs;
    RConnection iConn;
    TBool iConnOpen;
    TCommDbConnPref iPref;  // must live while Start() runs
    RSocket iSocket;
    TBool iSocketOpen;
    RHostResolver iResolver;
    TBool iResolverOpen;
    TNameEntry iNameEntry;
    TInetAddr iAddr;
    CPulinaWriter* iWriter;
    CPeriodic* iTimer;
    HBufC* iHost;
    TInt iPort;
    TBuf8<1024> iChunk;
    TSockXfrLength iChunkLen;
    TInt iTicksToRetry;
    TInt iRetryDelay;       // in ticks, doubles on each failure
    };

// ===========================================================================
// #pulina's history: chat.pulina.fi/backlog over TLS 1.2, by PulinaTls.exe
// ===========================================================================

class MHistoryObserver
    {
public:
    virtual void HistoryDoneL(const TDesC8& aBody) = 0;
    // Symbian error (< 0), BearSSL's (1-511) or pulhttps.h's PH_E_* (600-); aStep is
    // the last line of PulinaTls.exe's history.log ("dns -5120"), empty if it never ran
    virtual void HistoryFailedL(TInt aError, const TDesC& aStep) = 0;
    };

// Runs PulinaTls.exe (next to Pulina.app) and reads what it wrote. BearSSL lives in
// that EXE: to the SDK's GCC 2.9 its tables are writable data, which an app DLL
// can't have. The EXE joins the IRC link's access point without asking.
class CPulinaHistory : public CActive
    {
public:
    static CPulinaHistory* NewL(MHistoryObserver& aObserver, const TDesC& aAppDir);
    ~CPulinaHistory();
    void StartL(TUint32 aIap, const TDesC8& aPath, const TDesC8& aSeed);
    void Stop();
    TBool IsBusy() const { return iRunning; }

private:
    CPulinaHistory(MHistoryObserver& aObserver);
    void ConstructL(const TDesC& aAppDir);
    void RunL();
    void DoCancel();
    TInt RunError(TInt aError);
    static TInt Timeout(TAny* aSelf);

private:
    MHistoryObserver& iObserver;
    RProcess iProcess;
    TBool iRunning;
    CPeriodic* iTimer;
    TFileName iExe;         // PulinaTls.exe
    TFileName iOut;         // history.json, what it writes
    TFileName iReq;         // history.req, what it should do
    TFileName iLog;         // history.log, the steps it took
    };

// Writes queued byte strings to the socket one after another.
class CPulinaWriter : public CActive
    {
public:
    CPulinaWriter(RSocket& aSocket);
    ~CPulinaWriter();
    void QueueL(HBufC8* aData);     // takes ownership
    void Reset();
private:
    void Next();
    void RunL();
    void DoCancel();
private:
    RSocket& iSocket;
    RPointerArray<HBufC8> iQueue;
    };

// ===========================================================================
// What the view lays out: rows from the core, wrapped into screen lines
// ===========================================================================

struct TRowInfo                 // one row, copied out of the core so drawing never touches it
    {
    TInt iType;                 // PU_ROW_*
    TUint32 iLineId;
    TInt iKind;                 // PU_MSG ... (line rows)
    TInt iFlags;
    TUint32 iTs;
    TBool iCont;                // same group as the row above: no time or nick
    TBuf8<PU_NICK> iNick;
    TInt iTextPos, iTextLen;    // in iPool
    TInt iQuotePos, iQuoteLen;  // "nick: text" of the line it answers, in iPool
    TInt iIndent;               // first line starts this far in (the nick of a /me line)
    TInt iNReact;
    pu_react iReact[PU_REACTS];
    TInt iReactW;               // width of the reactions
    TBool iReactInline;         // drawn after the last text line
    };

enum TDispPart { EPartText, EPartQuote, EPartReacts };

struct TDispLine                // one line on the screen
    {
    TInt iRow;                  // in iRowInfo, 0 = the newest row
    TInt iStart, iLen;          // characters of the row's text
    TInt iPart;                 // TDispPart
    TBool iFirst;
    TBool iLast;                // the last text line of its row
    };

struct TPulinaTheme             // pulina.fi's colours (brand.css), and a light look
    {
    TRgb iBg, iPanel, iRaised, iLine, iText, iStrong, iDim, iFaint;
    TRgb iAccent, iAccentBg, iMention, iMentionBg, iSelBg, iError;
    TBool iLight;
    };

struct TFontChoice              // a text size there is on this phone
    {
    TInt iHeight;               // HeightInPixels of the font it gives
    TInt iRequest;              // the pixel height asked for
    TBool iSwiss;               // SwissA instead of the system font's typeface
    };

enum TViewMode { EModeChat, EModePeople, EModeReact, EModeWelcome, EModeRules };

// Emoji pictures are blended onto each background they can sit on
enum TEmojiBg { EEmojiBgChat, EEmojiBgSel, EEmojiBgMention, EEmojiBgRaised, EEmojiBgCount };

// ===========================================================================
// The view: tabs, the chat, the edit line, and the people / reaction / rules overlays
// ===========================================================================

class CPulinaView : public CCoeControl, public MConnObserver, public MHistoryObserver
    {
public:
    static CPulinaView* NewL(const TRect& aRect, const TDesC& aAppDir);
    ~CPulinaView();
    TKeyResponse OfferKeyEventL(const TKeyEvent& aKeyEvent, TEventCode aType);
    TCoeInputCapabilities InputCapabilities() const;
    void HandleCommandL(TInt aCommand);
    void DynInitMenuPaneL(CEikMenuPane* aMenuPane);
    void SetForegroundL(TBool aForeground);
    void QuitNow();
    void SendRaw(const char* aLine, TInt aLen);

    // MConnObserver
    void ConnStateL(TConnState aState, TInt aError);
    void ConnDataL(const TDesC8& aData);
    void ConnTickL();

    // MHistoryObserver
    void HistoryDoneL(const TDesC8& aBody);
    void HistoryFailedL(TInt aError, const TDesC& aStep);

private:
    void ConstructL(const TRect& aRect, const TDesC& aAppDir);
    void LoadConfigL();
    void SaveConfigL();
    void LoadRulesL();
    void LayoutRulesL();
    void RefreshPeopleL();
    void LoadEmojiL();
    void MakeEmojiStripsL();
    void SetTheme(TBool aLight);
    TFontSpec FontSpec(TBool aSwiss, TInt aPixels) const;
    void ListFontsL();
    TInt FontChoiceFor(TInt aHeight) const;
    void SetFontL(TInt aChoice);
    void ChangeFontL(TInt aDirection);
    void UpdateCbaL();
    void SetModeL(TViewMode aMode);
    void PositionEditor();
    void Connect();
    void StartHistoryL();
    void UpdateNow();
    void AfterCoreL();

    // Layout
    TInt CountComponentControls() const;
    CCoeControl* ComponentControl(TInt aIndex) const;
    void SizeChanged();
    TInt VisibleLines() const;
    void RelayoutL();
    void ExtendLayoutL(TInt aLines);
    void LayoutRowL(TInt aCoreRow);
    TInt AppendPoolL(const TText* aText, TInt aLen);
    TInt WrapWidth(const TRowInfo& aRow) const;
    TInt ReactWidth(const TRowInfo& aRow) const;
    TInt CharWidth(TText aChar) const;
    TInt TextWidth(const TDesC& aText) const;
    TInt FitChars(const TDesC& aText, TInt aWidth, TBool aBreakAtSpace) const;
    TPtrC RowText(const TRowInfo& aRow) const;
    TPtrC QuoteText(const TRowInfo& aRow) const;

    // Drawing
    void Draw(const TRect& aRect) const;
    void DrawStatusRow(CWindowGc& aGc) const;
    void ActivityText(TDes& aText) const;
    TInt PeopleListTop() const;
    void DrawChat(CWindowGc& aGc) const;
    void DrawDispLine(CWindowGc& aGc, const TDispLine& aLine, TInt aY) const;
    void NickLabel(const TRowInfo& aRow, TDes& aOut) const;
    void DrawReacts(CWindowGc& aGc, const TRowInfo& aRow, TInt aX, TInt aY, TEmojiBg aBg) const;
    TInt DrawRich(CWindowGc& aGc, const TDesC& aText, TInt aX, TInt aBaseline, TRgb aColour,
                  TEmojiBg aBg) const;
    void DrawEmoji(CWindowGc& aGc, TInt aIndex, TInt aX, TInt aBaseline, TEmojiBg aBg) const;
    void DrawPeople(CWindowGc& aGc) const;
    void DrawPalette(CWindowGc& aGc) const;
    void DrawWelcome(CWindowGc& aGc) const;
    TRgb NickColour(const TDesC8& aNick) const;

    // Keys and actions
    TKeyResponse ChatKeyL(const TKeyEvent& aKeyEvent);
    void SendCurrentL();
    void SelectL(TInt aDirection);
    void ClearSelection();
    void ScrollL(TInt aLines);
    void SwitchBufL(TInt aIndex);
    void ReplyL();
    void OpenPaletteL();
    void ReactL(TInt aSlot);
    void CompleteNickL();
    void JoinFromWelcomeL();
    void TargetLine(TInt& aBuf, TInt& aLine) const;
    TInt FindRowInfo(TUint32 aLineId) const;
    void ShowError(TInt aCode);
    void Notify();

private:
    pu_state* iCore;
    CPulinaConn* iConn;
    CPulinaHistory* iHistory;
    TUint32 iEntropy;       // the IRC traffic stirred up, for the TLS seed
    TBool iHistoryFailShown;
    CEikEdwin* iEditor;
    TFileName iAppDir;
    TViewMode iMode;
    TPulinaTheme iTheme;
    TBool iForeground;
    TBuf<80> iStatus;
    TBool iOnline;

    // Layout of the open buffer
    pu_row* iRows;
    TInt iRowsCap;
    TInt iNRows;
    TInt iNextRow;          // next core row to lay out, going back in time
    RArray<TRowInfo> iRowInfo;
    RArray<TDispLine> iDisp;    // newest first
    HBufC* iPool;
    TInt iScroll;           // screen lines scrolled up from the newest
    TUint32 iSelId;         // selected line, 0 = none
    TBool iNewBelow;        // lines came while scrolled up

    // Geometry
    const CFont* iFont;     // the chat's font (iOwnFont), smaller than the system's
    CFont* iOwnFont;
    TInt iFontPx;           // fontsize= in pulina.ini, 0 = the default
    RArray<TFontChoice> iFontChoices;   // by height, smallest first
    TInt iFontChoice;
    TInt iLineH, iAscent;
    TRect iChatRect, iEditRect, iPeopleRect;
    TRect iEditFrame;       // the frame drawn around the edit line
    TInt iTimeW, iNickW, iTextX;
    TInt16 iCharW[256];

    // People list, reaction palette
    RArray<TInt> iPeople;       // member indexes, sorted
    TInt iPeopleBuf;
    TInt iPeopleSel, iPeopleTop;
    TInt iPaletteSel;
    TInt iReactBuf;
    TUint32 iReactId;           // the line the palette reacts to
    TInt iDay;                  // to relabel "T\xE4n\xE4\xE4n" after midnight

    // Nick completion
    TBuf<PU_NICK> iCompleteWord;
    TInt iCompleteStart, iCompleteNth;
    TBool iCompleting;

    // Emoji: pictures from emoji.dat, blended per background
    HBufC8* iEmojiData;
    TInt iEmojiSrc;         // picture size in emoji.dat
    TInt iEmojiSize;        // on screen: no taller than the font
    TInt iEmojiCount;
    CFbsBitmap* iEmojiStrip[EEmojiBgCount];
    RArray<TInt> iEmojiTextW;   // fallback widths without pictures

    // Welcome and rules
    HBufC* iRules;
    RArray<TDispLine> iRulesLines;  // iRow = paragraph style, iStart/iLen into iRules
    TInt iRulesTop;
    TBool iRulesAccepted;
    TBuf8<PU_NICK> iNick;
    TBuf8<PU_NICK> iQUser;
    TBuf8<64> iQPass;
    };

// ===========================================================================
// App UI, document, application
// ===========================================================================

class CPulinaAppUi : public CEikAppUi
    {
public:
    void ConstructL();
    ~CPulinaAppUi();
private:
    void HandleCommandL(TInt aCommand);
    void HandleForegroundEventL(TBool aForeground);
    void DynInitMenuPaneL(TInt aResourceId, CEikMenuPane* aMenuPane);
private:
    CPulinaView* iView;
    };

class CPulinaDocument : public CEikDocument
    {
public:
    CPulinaDocument(CEikApplication& aApp) : CEikDocument(aApp) {}
private:
    CEikAppUi* CreateAppUiL() { return new(ELeave) CPulinaAppUi; }
    };

class CPulinaApplication : public CEikApplication
    {
private:
    TUid AppDllUid() const { return KUidPulinaApp; }
    CApaDocument* CreateDocumentL() { return new(ELeave) CPulinaDocument(*this); }
    };

#endif
