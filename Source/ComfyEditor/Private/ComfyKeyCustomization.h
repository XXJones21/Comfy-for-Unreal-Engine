// Copyright Comfy Org. All Rights Reserved.
#pragma once

#include "IDetailCustomization.h"

class FComfyKeyCustomization final : public IDetailCustomization
{
public:
	static TSharedRef<IDetailCustomization> MakeInstance();
	virtual void CustomizeDetails(IDetailLayoutBuilder& Builder) override;
};
