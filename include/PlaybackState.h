#pragma once
// PlaybackState.h - what the player is doing. In a header of its own so that a
// client can name the three states without the audio manager's header.
enum class PlaybackState { Stopped, Playing, Paused };
