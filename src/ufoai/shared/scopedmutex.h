/* Adapted for fnTech2 from UFO: Alien Invasion 2.5 (https://github.com/ufoaiorg/ufoai, GPL-2.0-or-later). */
#pragma once
#include "../ufoai_platform.h"
/* SDL include replaced by ufoai_platform.h */
/**
 * Ensures that a mutex is released once the scope is left
 */

namespace ufoai {

class ScopedMutex {
private:
	SDL_mutex *_mutex;
public:
	ScopedMutex (SDL_mutex *mutex) :
			_mutex(mutex)
	{
		SDL_LockMutex(_mutex);
	}

	~ScopedMutex ()
	{
		SDL_UnlockMutex(_mutex);
	}
};

} // namespace ufoai
