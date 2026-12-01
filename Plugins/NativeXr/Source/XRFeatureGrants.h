#pragma once

#include <algorithm>
#include <string>
#include <vector>

namespace Babylon
{
    namespace Plugins
    {
        // The outcome of resolving an XRSessionInit's feature lists against what the XR backend supports.
        struct XRFeatureGrants
        {
            // The value of XRSession.enabledFeatures (https://immersive-web.github.io/webxr/#dom-xrsession-enabledfeatures).
            std::vector<std::string> EnabledFeatures{};

            // Required features the backend cannot deliver. When not empty, requestSession must reject with a
            // NotSupportedError and the session must not start.
            std::vector<std::string> UnsupportedRequiredFeatures{};
        };

        // Resolves the features a session is granted, following https://immersive-web.github.io/webxr/#resolve-the-requested-features:
        //  - each requested feature (requiredFeatures, then optionalFeatures) is granted once, in request order, if the
        //    backend supports it;
        //  - a required feature the backend does not support (including a string that names no feature) is reported in
        //    UnsupportedRequiredFeatures;
        //  - an optional feature the backend does not support is left out.
        // The one deliberate difference from the browser rule: features that Babylon Native lets an application turn
        // on during the session (onDemandFeatures) are granted whenever the backend supports them, requested or not.
        // Platform neutral and free of JavaScript types so that it can be unit tested on every platform.
        inline XRFeatureGrants ResolveXRFeatureGrants(
            const std::vector<std::string>& requiredFeatures,
            const std::vector<std::string>& optionalFeatures,
            const std::vector<std::string>& supportedFeatures,
            const std::vector<std::string>& onDemandFeatures)
        {
            const auto contains = [](const std::vector<std::string>& features, const std::string& feature) {
                return std::find(features.begin(), features.end(), feature) != features.end();
            };

            XRFeatureGrants grants{};
            const auto grant = [&](const std::string& feature) {
                if (!contains(grants.EnabledFeatures, feature))
                {
                    grants.EnabledFeatures.push_back(feature);
                }
            };

            for (const auto& feature : requiredFeatures)
            {
                if (contains(supportedFeatures, feature))
                {
                    grant(feature);
                }
                else if (!contains(grants.UnsupportedRequiredFeatures, feature))
                {
                    grants.UnsupportedRequiredFeatures.push_back(feature);
                }
            }

            for (const auto& feature : optionalFeatures)
            {
                if (contains(supportedFeatures, feature))
                {
                    grant(feature);
                }
            }

            for (const auto& feature : onDemandFeatures)
            {
                if (contains(supportedFeatures, feature))
                {
                    grant(feature);
                }
            }

            return grants;
        }
    }
}
