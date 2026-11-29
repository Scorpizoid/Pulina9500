// PulinaApp.cpp
// App UI and the DLL entry points.

#include <eikenv.h>
#include <eikon.hrh>
#include <eikmenup.h>

#include "Pulina.h"
#include "Pulina.hrh"
#include <Pulina.rsg>

void CPulinaAppUi::ConstructL()
    {
    BaseConstructL();
    // pulina.ini, rules.txt and emoji.dat live next to Pulina.app, on C: or D:.
    // AppFullName() returns a temporary, and TParsePtrC only points at what it gets:
    // keep the name in a variable while the parse is used
    TFileName appName(Application()->AppFullName());
    TParsePtrC app(appName);
    iView = CPulinaView::NewL(ClientRect(), app.DriveAndPath());
    AddToStackL(iView);
    }

CPulinaAppUi::~CPulinaAppUi()
    {
    if (iView)
        {
        RemoveFromStack(iView);
        delete iView;
        }
    }

void CPulinaAppUi::HandleCommandL(TInt aCommand)
    {
    if (aCommand == EEikCmdExit)
        {
        if (iView)
            iView->QuitNow();
        Exit();
        return;
        }
    if (iView)
        iView->HandleCommandL(aCommand);
    }

void CPulinaAppUi::HandleForegroundEventL(TBool aForeground)
    {
    CEikAppUi::HandleForegroundEventL(aForeground);
    if (iView)
        iView->SetForegroundL(aForeground);
    }

void CPulinaAppUi::DynInitMenuPaneL(TInt aResourceId, CEikMenuPane* aMenuPane)
    {
    if (aResourceId == R_PULINA_MENU && iView)
        iView->DynInitMenuPaneL(aMenuPane);
    }

// Polymorphic DLL entry points

EXPORT_C CApaApplication* NewApplication()
    {
    return new CPulinaApplication;
    }

GLDEF_C TInt E32Dll(TDllReason /*aReason*/)
    {
    return KErrNone;
    }
