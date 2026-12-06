// entry.cpp - the VST3 factory of one Peacock plugin. The build defines what it needs from
// plugin.json and desktop/plugins.txt (see desktop/CMakeLists.txt).
//
// SPDX-License-Identifier: MIT

#include "adapter.h"

#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "public.sdk/source/main/pluginfactory.h"

#ifndef PEACOCK_NAME
  #error "build with PEACOCK_NAME, PEACOCK_VENDOR, PEACOCK_UID, PEACOCK_VERSION, PEACOCK_SUBCATEGORIES, PEACOCK_HIDDEN"
#endif

namespace peacock::vst3 {

const Config& config()
{
    static const Config c {PEACOCK_NAME, PEACOCK_VENDOR, PEACOCK_UID, PEACOCK_VERSION, PEACOCK_SUBCATEGORIES,
                           PEACOCK_HIDDEN};
    return c;
}

}  // namespace peacock::vst3

using namespace Steinberg;

SMTG_EXPORT_SYMBOL IPluginFactory* PLUGIN_API GetPluginFactory()
{
    if (gPluginFactory == nullptr)
    {
        static PFactoryInfo factoryInfo(PEACOCK_VENDOR, "", "", Vst::kDefaultFactoryFlags);
        gPluginFactory = new CPluginFactory(factoryInfo);
        TUID cid;
        peacock::vst3::classId(cid);
        // Processor and controller are one object, so the class is not distributable.
        static PClassInfo2 info(cid, PClassInfo::kManyInstances, kVstAudioEffectClass, PEACOCK_NAME, 0,
                                PEACOCK_SUBCATEGORIES, PEACOCK_VENDOR, PEACOCK_VERSION, kVstVersionString);
        gPluginFactory->registerClass(&info, peacock::vst3::Adapter::createInstance);
    }
    else
    {
        gPluginFactory->addRef();
    }
    return gPluginFactory;
}
