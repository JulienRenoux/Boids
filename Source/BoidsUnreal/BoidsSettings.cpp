#include "BoidsSettings.h"
#include "UObject/ObjectSaveContext.h"

void UBoidsSettings::PostEditChangeProperty( struct FPropertyChangedEvent& PropertyChangedEvent)
{
    Super::PostEditChangeProperty(PropertyChangedEvent);
    OnSaved.Broadcast(this);
}