# Started by a5100-settings.rc. Each line costs the camera's processor half a second, just when somebody wants to take a photo, so this is done once: Android keeps the settings, and what the person changes later stays.
# Another number, after a change here, does it again.
done=/data/a5100/settings/1
[ -e $done ] && exit
set -e
for s in window_animation_scale transition_animation_scale animator_duration_scale; do cmd settings put global $s 0; done
# The camera app has sounds of its own (Sounds.java). Android shall make none. It chooses a sound for messages at its first start if this says that it has not done so.
for s in "system sound_effects_enabled" "system lockscreen_sounds_enabled" "secure charging_sounds_enabled" "global power_sounds_enabled"; do cmd settings put $s 0; done
cmd settings put system notification_sound_set 1; cmd settings delete system notification_sound
touch $done
