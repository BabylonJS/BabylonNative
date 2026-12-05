#pragma once

#include <algorithm>
#include <string>
#include <vector>

namespace Babylon
{
    namespace Plugins
    {
        // Computes the value of XRSession.enabledFeatures (https://immersive-web.github.io/webxr/#dom-xrsession-enabledfeatures)
        // from an XRSessionInit's feature lists and the features the XR backend supports:
        //  - each requested feature (requiredFeatures, then optionalFeatures) is listed once, in request order, if the
        //    backend supports it;
        //  - a requested feature the backend does not support, or a string that names no feature, is left out. This
        //    applies to required features too: unlike the spec, an unsupported required feature does not fail the request.
        //  - viewer is also listed by default when supported;
        //  - features that Babylon Native lets an application start using during the session without a request
        //    (onDemandFeatures) are listed whenever the backend supports them, requested or not. This is the one
        //    deliberate difference from the browser rule for which features are enabled.
        // Platform neutral and free of JavaScript types so that it can be unit tested on every platform.
        inline std::vector<std::string> ResolveXREnabledFeatures(
            const std::vector<std::string>& requiredFeatures,
            const std::vector<std::string>& optionalFeatures,
            const std::vector<std::string>& supportedFeatures,
            const std::vector<std::string>& onDemandFeatures)
        {
            std::vector<std::string> enabledFeatures{};
            const auto enableFeature = [&](const std::string& feature) {
                if (std::find(supportedFeatures.begin(), supportedFeatures.end(), feature) != supportedFeatures.end() &&
                    std::find(enabledFeatures.begin(), enabledFeatures.end(), feature) == enabledFeatures.end())
                {
                    enabledFeatures.push_back(feature);
                }
            };
            const auto enableIfSupported = [&](const std::vector<std::string>& features) {
                for (const auto& feature : features)
                {
                    enableFeature(feature);
                }
            };

            enableIfSupported(requiredFeatures);
            enableIfSupported(optionalFeatures);
            enableFeature("viewer");
            enableIfSupported(onDemandFeatures);
            return enabledFeatures;
        }
    }
}
