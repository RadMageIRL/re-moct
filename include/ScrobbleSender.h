#pragma once

// ScrobbleSender.h - sends what the scrobble rule decided to Last.fm and
// ListenBrainz. Experimental (detachable engine). Kept apart from the services
// so that they can be built and tested without the two clients and without the
// network.

#include "PlaybackServices.h"

#include <functional>

namespace services {

// A sender for PlaybackServices::send. Each request goes out on a thread of its
// own, as it always did; the accounts are read from `store` at that moment.
// `store` must outlive the sender.
std::function<void(const scrobble::Decision&)> accountSender(const Store& store);

} // namespace services
