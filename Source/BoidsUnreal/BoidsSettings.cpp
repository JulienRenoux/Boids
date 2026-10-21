#include "BoidsSettings.h"
//#include "UObject/Object.h"
#include "UObject/ObjectSaveContext.h"


void UBoidsSettings::PostSaveRoot(FObjectPostSaveRootContext Context)
{
    Super::PostSaveRoot(Context);

    if(!Context.SaveSucceeded()) //|| Context.IsFromAutoSave() || Context.IsProceduralSave() || Context.IsCooking())
    {
        return;
    }

    OnSaved.Broadcast(this);
}