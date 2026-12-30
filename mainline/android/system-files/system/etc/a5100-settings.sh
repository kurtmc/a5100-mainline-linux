# Started by a5100-settings.rc
for s in window_animation_scale transition_animation_scale animator_duration_scale; do cmd settings put global $s 0; done
# The camera app has sounds of its own (Sounds.java)
for s in "system sound_effects_enabled" "system lockscreen_sounds_enabled" "secure charging_sounds_enabled"; do cmd settings put $s 0; done
