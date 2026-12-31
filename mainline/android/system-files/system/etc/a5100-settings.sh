# Started by a5100-settings.rc. Each line costs the camera's processor half a second, just when somebody wants to take a photo, so this is done once: Android keeps the settings, and what the person changes later stays.
# So a new setting gets a step of its own, for the cameras that have done the others already.
done=/data/a5100/settings
if [ ! -e $done/2 ]; then
	# At the first start of each day Android reads every installed app to the end for a report to Google about known bad addresses, which nobody gets here: 4 thousand million instructions
	cmd settings put global network_watchlist_enabled 0
	# Of Android's own sounds five of each kind are left (system-remove.txt). A sound that a person chose before and that is gone would be silence. It becomes the default one
	media=content://media/internal/audio/media
	for k in ringtone:ringtones notification_sound:notifications alarm_alert:alarms; do
		s=${k%:*}; u=$(cmd settings get system $s)
		case $u in $media/*) ;; *) continue;; esac  # none, or a file of the person's own
		[ "$(content read --uri "$u" 2> /dev/null | head -c 4)" = OggS ] && continue
		id=$(content query --uri $media --projection _id --where "_data='/system/product/media/audio/${k#*:}/$(getprop ro.config.$s)'" | sed -n 's/.*_id=//p')
		[ -n "$id" ] && cmd settings put system $s "$media/$id"
	done
	touch $done/2
fi
[ -e $done/1 ] && exit
set -e
for s in window_animation_scale transition_animation_scale animator_duration_scale; do cmd settings put global $s 0; done
# The camera app has sounds of its own (Sounds.java). Android shall make none. It chooses a sound for messages at its first start if this says that it has not done so.
for s in "system sound_effects_enabled" "system lockscreen_sounds_enabled" "secure charging_sounds_enabled" "global power_sounds_enabled"; do cmd settings put $s 0; done
cmd settings put system notification_sound_set 1; cmd settings delete system notification_sound
touch $done/1
