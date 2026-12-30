/* mm-quiet.so: preloaded into ModemManager (modemmanager.sh), keeps the
 * modem's data-dormancy reports off.
 *
 * ModemManager's QMI bearer asks for the WDS event report's dormancy status
 * (qmi_message_wds_set_event_report_input_set_dormancy_status), and it only
 * logs it. The modem then sends one each time the data link goes active and
 * one when it goes dormant again about 10 s later: with mobile data carrying
 * the uplink (Android's push connection through a sleep), each exchange woke
 * the phone twice, and three sleeps in five ended within 24-42 s (October 16;
 * ModemManager's debug log: 14 WDS "Dormancy Status" indications against 3
 * NAS "System Info" in the window). Android's radio layer filters the same
 * report (DATA_CALL_DORMANCY_CHANGED) while the screen is off.
 *
 * Built on the phone: gcc -shared -fPIC -O2 -o mm-quiet.so mm-quiet.c
 */
#define _GNU_SOURCE
#include <dlfcn.h>

typedef int gboolean;
typedef struct _GError GError;
typedef struct _QmiMessageWdsSetEventReportInput QmiMessageWdsSetEventReportInput;

gboolean qmi_message_wds_set_event_report_input_set_dormancy_status(QmiMessageWdsSetEventReportInput *self,
								     gboolean value, GError **error)
{
	static gboolean (*real)(QmiMessageWdsSetEventReportInput *, gboolean, GError **);

	(void)value;
	if (!real)
		real = (gboolean (*)(QmiMessageWdsSetEventReportInput *, gboolean, GError **))
			dlsym(RTLD_NEXT, "qmi_message_wds_set_event_report_input_set_dormancy_status");
	return real ? real(self, 0, error) : 1;
}
