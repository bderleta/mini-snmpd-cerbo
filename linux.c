/* Linux backend
 *
 * Copyright (C) 2008-2010  Robert Ernst <robert.ernst@linux-solutions.at>
 * Copyright (C) 2015-2020  Joachim Nilsson <troglobit@gmail.com>
 *
 * This file may be distributed and/or modified under the terms of the
 * GNU General Public License version 2 as published by the Free Software
 * Foundation and appearing in the file LICENSE.GPL included in the
 * packaging of this file.
 *
 * This file is provided AS IS with NO WARRANTY OF ANY KIND, INCLUDING THE
 * WARRANTY OF DESIGN, MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See COPYING for GPL licensing information.
 */
#ifdef __linux__

#include <netpacket/packet.h>
#include <sys/sysinfo.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/vfs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <syslog.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <ifaddrs.h>
#include <errno.h>
#include <ctype.h>
#include <time.h>
#include <math.h>
#include <dirent.h>
#include <limits.h>

#include "mini-snmpd.h"


/* We need the uptime in 1/100 seconds, so we can't use sysinfo() */
unsigned int get_process_uptime(void)
{
	static unsigned int uptime_start = 0;
	unsigned int uptime_now = get_system_uptime();

	if (uptime_start == 0)
		uptime_start = uptime_now;

	return uptime_now - uptime_start;
}

/* We need the uptime in 1/100 seconds, so we can't use sysinfo() */
unsigned int get_system_uptime(void)
{
	char buf[128];

	if (read_file("/proc/uptime", buf, sizeof(buf)) == -1)
		return -1;

	return (unsigned int)(atof(buf) * 100);
}

void get_loadinfo(loadinfo_t *loadinfo)
{
	char buf[128];
	char *ptr;
	int i;

	memset(loadinfo, 0, sizeof(loadinfo_t));
	if (read_file("/proc/loadavg", buf, sizeof(buf)) == -1)
		return;

	ptr = buf;
	for (i = 0; i < 3; i++) {
		while (isspace(*ptr))
			ptr++;

		if (*ptr == 0)
			continue;

		loadinfo->avg[i] = strtod(ptr, &ptr) * 100;
	}
}

void get_meminfo(meminfo_t *meminfo)
{
	field_t fields[] = {
		{ "MemTotal",  1, { &meminfo->total   }},
		{ "MemFree",   1, { &meminfo->free    }},
		{ "MemShared", 1, { &meminfo->shared  }},
		{ "Buffers",   1, { &meminfo->buffers }},
		{ "Cached",    1, { &meminfo->cached  }},
	};

	memset(meminfo, 0, sizeof(meminfo_t));
	parse_file("/proc/meminfo", fields, NELEMS(fields), 0);
}

void get_cpuinfo(cpuinfo_t *cpuinfo)
{
	/* skipping `steal`, `guest` and `guest_nice` as they aren't being used in Venus OS */
	field_t fields[] = {
		{ "cpu ",  7, { 
			&cpuinfo->cpu_raw_user, &cpuinfo->cpu_raw_nice, 
			&cpuinfo->cpu_raw_system, &cpuinfo->cpu_raw_idle, 
			&cpuinfo->cpu_raw_iowait, &cpuinfo->cpu_raw_irq, 
			&cpuinfo->cpu_raw_softirq 
		}},
		{ "intr", 1,  { &cpuinfo->intr }},
		{ "ctxt", 1,  { &cpuinfo->ctxt }},
	};
	
	memset(cpuinfo, 0, sizeof(cpuinfo_t));
	parse_file("/proc/stat", fields, NELEMS(fields), 0);
	
	double total_delta = (
		cpuinfo->cpu_raw_user + cpuinfo->cpu_raw_nice + 
		cpuinfo->cpu_raw_system + cpuinfo->cpu_raw_idle + 
		cpuinfo->cpu_raw_iowait + cpuinfo->cpu_raw_irq + 
		cpuinfo->cpu_raw_softirq
	) - (
		g_prev_cpuinfo.cpu_raw_user + g_prev_cpuinfo.cpu_raw_nice + 
		g_prev_cpuinfo.cpu_raw_system + g_prev_cpuinfo.cpu_raw_idle + 
		g_prev_cpuinfo.cpu_raw_iowait + g_prev_cpuinfo.cpu_raw_irq + 
		g_prev_cpuinfo.cpu_raw_softirq
	);
	double user_delta = (cpuinfo->cpu_raw_user - g_prev_cpuinfo.cpu_raw_user);
	double system_delta = (cpuinfo->cpu_raw_system - g_prev_cpuinfo.cpu_raw_system);
	double idle_delta = (cpuinfo->cpu_raw_idle - g_prev_cpuinfo.cpu_raw_idle);
	
	if (total_delta > 0) { 
		cpuinfo->cpu_user = (long)(user_delta / total_delta * 100.0);
		cpuinfo->cpu_system = (long)(system_delta / total_delta * 100.0);
		cpuinfo->cpu_idle = (long)(idle_delta / total_delta * 100.0);
	}
	
	memcpy(&g_prev_cpuinfo, cpuinfo, sizeof(cpuinfo_t));
}

void get_ipinfo(ipinfo_t *ipinfo)
{
	long long garbage;
	field_t fields[] = {
		{ "Ip", 13,
		  { &ipinfo->ipForwarding,
		    &ipinfo->ipDefaultTTL,
		    &garbage,
		    &garbage,
		    &garbage,
		    &garbage,
		    &garbage,
		    &garbage,
		    &garbage,
		    &garbage,
		    &garbage,
		    &garbage,
		    &ipinfo->ipReasmTimeout } },
	};

	memset(ipinfo, 0, sizeof(ipinfo_t));
	parse_file("/proc/net/snmp", fields, NELEMS(fields), 1);
}

/* Cerbo GX-specific readouts */
void get_cerboinfo(cerboinfo_t *cerboinfo) {
	memset(cerboinfo, 0, sizeof(cerboinfo_t));
	strcpy(cerboinfo->relay1, "-1");
	strcpy(cerboinfo->relay2, "-1");
	long int relay;
	if (read_file_long("/sys/class/gpio/gpio35/value", &relay) == 0 && relay >= 0 && relay <= 1) {
		cerboinfo->relay1[0] = '0' + relay;
		cerboinfo->relay1[1] = 0;
	}
	if (read_file_long("/sys/class/gpio/gpio36/value", &relay) == 0 && relay >= 0 && relay <= 1) {
		cerboinfo->relay2[0] = '0' + relay;
		cerboinfo->relay2[1] = 0;
	}
}

int is_thermal_zone(const struct dirent *entry)
{
   return (0 == strncmp(entry->d_name, "thermal_zone", strlen("thermal_zone")));
}

int is_hwmon(const struct dirent *entry)
{
   return (0 == strncmp(entry->d_name, "hwmon", strlen("hwmon")));
}

void scan_tempsensor_dir(
	tempsensorinfo_t *tempsensorinfo, 
	const char* dir, 
	int (*filter)(const struct dirent *),
	const char* temp_node,
	const char* name_node
	
) {
	struct dirent **namelist;
	char path[PATH_MAX];
	char buf[LINE_MAX];
	int n = scandir(dir, &namelist, filter, alphasort);
	if (n == -1) {
	   perror("scandir");
	   return;
	}
	while (n-- && g_tempsensor_list_length < MAX_NR_TEMPSENSORS) {
		long int temp;
		int tempPathWritten = snprintf(path, PATH_MAX, "/%s/%s/%s", dir, namelist[n]->d_name, temp_node);
		if (tempPathWritten <= 0 || tempPathWritten >= PATH_MAX)
			continue; /* Error or buffer overflow */
		if (read_file_long(path, &temp))
			continue; /* Error reading */
		int typePathWritten = snprintf(path, PATH_MAX, "/%s/%s/%s", dir, namelist[n]->d_name, name_node);
		if (typePathWritten <= 0 || typePathWritten >= PATH_MAX)
			continue; /* Error or buffer overflow */
		if (read_file_line(path, buf, sizeof(buf)) == 0) {
			strncpy_t(tempsensorinfo->device[g_tempsensor_list_length], LINE_MAX, buf, strlen(buf));
			tempsensorinfo->value[g_tempsensor_list_length] = temp;
			tempsensorinfo->index[g_tempsensor_list_length] = g_tempsensor_list_length + 1;
			g_tempsensor_list_length++;
		}
		free(namelist[n]);
	}
	free(namelist);
}

void get_tempsensorinfo (tempsensorinfo_t *tempsensorinfo) {
	g_tempsensor_list_length = 0;
	memset(tempsensorinfo, 0, sizeof(tempsensorinfo_t));
	scan_tempsensor_dir(tempsensorinfo, "/sys/class/thermal", is_thermal_zone, "temp", "type");
	scan_tempsensor_dir(tempsensorinfo, "/sys/class/hwmon", is_hwmon, "temp1_input", "name");
}

void get_tcpinfo(tcpinfo_t *tcpinfo)
{
	field_t fields[] = {
		{ "Tcp", 14,
		  { &tcpinfo->tcpRtoAlgorithm,
		    &tcpinfo->tcpRtoMin,
		    &tcpinfo->tcpRtoMax,
		    &tcpinfo->tcpMaxConn,
		    &tcpinfo->tcpActiveOpens,
		    &tcpinfo->tcpPassiveOpens,
		    &tcpinfo->tcpAttemptFails,
		    &tcpinfo->tcpEstabResets,
		    &tcpinfo->tcpCurrEstab,
		    &tcpinfo->tcpInSegs,
		    &tcpinfo->tcpOutSegs,
		    &tcpinfo->tcpRetransSegs,
		    &tcpinfo->tcpInErrs,
		    &tcpinfo->tcpOutRsts } },
	};

	if (parse_file("/proc/net/snmp", fields, NELEMS(fields), 1))
		memset(tcpinfo, 0, sizeof(tcpinfo_t));
}

void get_udpinfo(udpinfo_t *udpinfo)
{
	field_t fields[] = {
		{ "Udp", 4,
		  { &udpinfo->udpInDatagrams,
		    &udpinfo->udpNoPorts,
		    &udpinfo->udpInErrors,
		    &udpinfo->udpOutDatagrams } },
	};

	if (parse_file("/proc/net/snmp", fields, NELEMS(fields), 1))
		memset(udpinfo, 0, sizeof(udpinfo_t));
}


void get_diskinfo(diskinfo_t *diskinfo)
{
	struct statfs fs;
	size_t i;

	memset(diskinfo, 0, sizeof(*diskinfo));
	for (i = 0; i < g_disk_list_length; i++) {
		if (statfs(g_disk_list[i], &fs) == -1)
			continue;

		diskinfo->total[i] = ((float)fs.f_blocks * fs.f_bsize) / 1024;
		diskinfo->free[i]  = ((float)fs.f_bfree  * fs.f_bsize) / 1024;
		diskinfo->used[i]  = ((float)(fs.f_blocks - fs.f_bfree) * fs.f_bsize) / 1024;
		diskinfo->blocks_used_percent[i] =
			((float)(fs.f_blocks - fs.f_bfree) * 100 + fs.f_blocks - 1) / fs.f_blocks;
		if (fs.f_files <= 0)
			diskinfo->inodes_used_percent[i] = 0;
		else
			diskinfo->inodes_used_percent[i] =
				((float)(fs.f_files - fs.f_ffree) * 100 + fs.f_files - 1) / fs.f_files;
	}
}

void get_netinfo(netinfo_t *netinfo)
{
	struct ifaddrs *ifap, *ifa;
	field_t fields[MAX_NR_INTERFACES + 1];

	if (getifaddrs(&ifap) < 0)
		return;

	memset(fields, 0, sizeof(fields));
	memset(netinfo, 0, sizeof(*netinfo));

	for (ifa = ifap; ifa; ifa = ifa->ifa_next) {
		struct sockaddr_in *addr, *mask, *bcaddr;
		struct sockaddr_ll *sll;
		int i;

		if (!ifa->ifa_addr)
			continue;

		i = find_ifname(ifa->ifa_name);
		if (i == -1)
			continue;

		switch (ifa->ifa_addr->sa_family) {
		case AF_INET:
			if (!ifa->ifa_addr || !ifa->ifa_netmask)
				continue;

			addr = (struct sockaddr_in *)ifa->ifa_addr;
			mask = (struct sockaddr_in *)ifa->ifa_netmask;
			if (addr) {
				netinfo->in_addr[i] = ntohl(addr->sin_addr.s_addr);
				netinfo->in_mask[i] = ntohl(mask->sin_addr.s_addr);
			}

			bcaddr = (struct sockaddr_in *)ifa->ifa_broadaddr;
			if (bcaddr && (ifa->ifa_flags & IFF_BROADCAST)) {
				netinfo->in_bcaddr[i] = ntohl(bcaddr->sin_addr.s_addr);
				netinfo->in_bcent[i]  = netinfo->in_bcaddr[i] ? 1 : 0;
			}
			break;

		case AF_INET6:
			/* XXX: Not supported yet */
			break;

		default:
			break;
		}

		if (!netinfo->stats[i]) {
			if (ifa->ifa_flags & IFF_POINTOPOINT)
				netinfo->if_type[i] = 23; /* ppp(23) */
			else if (ifa->ifa_flags & IFF_LOOPBACK)
				netinfo->if_type[i] = 24; /* softwareLoopback(24) */
			else
				netinfo->if_type[i] = 6; /* ethernetCsmacd(6) */

			if (ifa->ifa_flags & IFF_UP)
				netinfo->status[i] = (ifa->ifa_flags & IFF_RUNNING) ? 1 : 7;
			else
				netinfo->status[i] = 2;

			sll = (struct sockaddr_ll *)ifa->ifa_addr;
			memcpy(netinfo->mac_addr[i], sll->sll_addr, sizeof(netinfo->mac_addr[i]));

			if (ethtool_gstats(i, netinfo, &fields[i]) < 0) {
				/* XXX: Tx multicast and Rx/Tx broadcast not available atm. */
				fields[i].prefix    = g_interface_list[i];
				fields[i].len       = 12;
				fields[i].value[0]  = &netinfo->rx_bytes[i];
				fields[i].value[1]  = &netinfo->rx_packets[i];
				fields[i].value[2]  = &netinfo->rx_errors[i];
				fields[i].value[3]  = &netinfo->rx_drops[i];
				fields[i].value[7]  = &netinfo->rx_mc_packets[i];
				fields[i].value[8]  = &netinfo->tx_bytes[i];
				fields[i].value[9]  = &netinfo->tx_packets[i];
				fields[i].value[10] = &netinfo->tx_errors[i];
				fields[i].value[11] = &netinfo->tx_drops[i];
			}

			if (-1 == read_file_value(&netinfo->if_mtu[i], "/sys/class/net/%s/mtu", g_interface_list[i]))
				netinfo->if_mtu[i] = 1500; /* Fallback */

			if (-1 == read_file_value(&netinfo->if_speed[i], "/sys/class/net/%s/speed", g_interface_list[i]))
				netinfo->if_speed[i] = 1000; /* Fallback */
			netinfo->if_speed[i] *= 1000000;     /* to bps */

			netinfo->ifindex[i] = if_nametoindex(ifa->ifa_name);

			/* XXX: Need better tracking on Linux, c.f. FreeBSD ... */
			netinfo->lastchange[1] = get_process_uptime();
			netinfo->stats[i] = 1;
		}
	}

	parse_file("/proc/net/dev", fields, NELEMS(fields), 0);
	freeifaddrs(ifap);
}

/* Victron D-Bus service discovery and data retrieval */
static char g_victron_service[128] = "";

static int victron_discover_service(void)
{
	FILE *fp;
	char line[256];

	if (g_victron_service[0] != '\0')
		return 0;

	fp = popen("dbus-send --system --print-reply --dest=org.freedesktop.DBus "
		   "/org/freedesktop/DBus org.freedesktop.DBus.ListNames 2>/dev/null", "r");
	if (!fp)
		return -1;

	while (fgets(line, sizeof(line), fp)) {
		char *start;

		if ((start = strstr(line, "com.victronenergy.multi.")) != NULL) {
			char *end = strchr(start, '"');
			if (end) {
				*end = '\0';
				strncpy(g_victron_service, start, sizeof(g_victron_service) - 1);
				g_victron_service[sizeof(g_victron_service) - 1] = '\0';
				break;
			}
		}
	}

	pclose(fp);
	return (g_victron_service[0] != '\0') ? 0 : -1;
}

static int victron_dbus_get_int(const char *path, int scale)
{
	FILE *fp;
	char cmd[512];
	char line[256];
	int result = 0;

	if (g_victron_service[0] == '\0')
		return 0;

	snprintf(cmd, sizeof(cmd),
		"dbus-send --system --print-reply --dest=%s /%s "
		"com.victronenergy.BusItem.GetValue 2>/dev/null",
		g_victron_service, path);

	fp = popen(cmd, "r");
	if (!fp)
		return 0;

	while (fgets(line, sizeof(line), fp)) {
		char *ptr;

		if ((ptr = strstr(line, "int32 ")) != NULL) {
			result = atoi(ptr + 6) * scale;
			break;
		}
		if ((ptr = strstr(line, "int16 ")) != NULL) {
			result = atoi(ptr + 6) * scale;
			break;
		}
		if ((ptr = strstr(line, "double ")) != NULL) {
			result = (int)(atof(ptr + 7) * scale);
			break;
		}
	}

	pclose(fp);
	return result;
}

static void victron_dbus_get_str(const char *path, char *buf, size_t buflen)
{
	FILE *fp;
	char cmd[512];
	char line[256];

	buf[0] = '\0';

	if (g_victron_service[0] == '\0')
		return;

	snprintf(cmd, sizeof(cmd),
		"dbus-send --system --print-reply --dest=%s /%s "
		"com.victronenergy.BusItem.GetValue 2>/dev/null",
		g_victron_service, path);

	fp = popen(cmd, "r");
	if (!fp)
		return;

	while (fgets(line, sizeof(line), fp)) {
		char *start, *end;

		if ((start = strstr(line, "string \"")) != NULL) {
			start += 8;
			end = strchr(start, '"');
			if (end) {
				*end = '\0';
				strncpy(buf, start, buflen - 1);
				buf[buflen - 1] = '\0';
			}
			break;
		}
	}

	pclose(fp);
}

void get_victroninfo(victroninfo_t *info)
{
	static victroninfo_t cached_info;
	static time_t last_update = 0;
	static int initialized = 0;
	time_t now;
	int i;

	now = time(NULL);
	if (initialized && (now - last_update) < 5) {
		memcpy(info, &cached_info, sizeof(*info));
		return;
	}

	memset(info, 0, sizeof(*info));

	if (victron_discover_service() < 0)
		return;

	/* AC Input */
	info->ac_in.active_input = victron_dbus_get_int("Ac/ActiveIn/ActiveInput", 1);
	info->ac_in.l1_frequency = victron_dbus_get_int("Ac/In/1/L1/F", 100);
	info->ac_in.l1_current   = victron_dbus_get_int("Ac/In/1/L1/I", 100);
	info->ac_in.l1_voltage   = victron_dbus_get_int("Ac/In/1/L1/V", 100);
	info->ac_in.l1_power     = victron_dbus_get_int("Ac/In/1/L1/P", 1);

	/* AC Output */
	info->ac_out.l1_frequency     = victron_dbus_get_int("Ac/Out/L1/F", 100);
	info->ac_out.l1_current       = victron_dbus_get_int("Ac/Out/L1/I", 100);
	info->ac_out.l1_voltage       = victron_dbus_get_int("Ac/Out/L1/V", 100);
	info->ac_out.l1_power         = victron_dbus_get_int("Ac/Out/L1/P", 1);
	info->ac_out.l1_nominal_power = victron_dbus_get_int("Ac/Out/L1/NominalInverterPower", 1);

	/* Alarms */
	info->alarms.energy_meter_missing = victron_dbus_get_int("Alarms/EnergyMeterMissing", 1);
	info->alarms.grid_lost            = victron_dbus_get_int("Alarms/GridLost", 1);
	info->alarms.high_temperature     = victron_dbus_get_int("Alarms/HighTemperature", 1);
	info->alarms.high_voltage         = victron_dbus_get_int("Alarms/HighVoltage", 1);
	info->alarms.high_voltage_ac_out  = victron_dbus_get_int("Alarms/HighVoltageAcOut", 1);
	info->alarms.low_soc              = victron_dbus_get_int("Alarms/LowSoc", 1);
	info->alarms.low_voltage          = victron_dbus_get_int("Alarms/LowVoltage", 1);
	info->alarms.low_voltage_ac_out   = victron_dbus_get_int("Alarms/LowVoltageAcOut", 1);
	info->alarms.overload             = victron_dbus_get_int("Alarms/Overload", 1);
	info->alarms.phase_rotation       = victron_dbus_get_int("Alarms/PhaseRotation", 1);
	info->alarms.ripple               = victron_dbus_get_int("Alarms/Ripple", 1);
	info->alarms.short_circuit        = victron_dbus_get_int("Alarms/ShortCircuit", 1);

	/* DC / Battery */
	info->dc.current        = victron_dbus_get_int("Dc/0/Current", 100);
	info->dc.power          = victron_dbus_get_int("Dc/0/Power", 1);
	info->dc.ripple_voltage = victron_dbus_get_int("Dc/0/RippleVoltage", 1000);
	info->dc.temperature    = victron_dbus_get_int("Dc/0/Temperature", 10);
	info->dc.voltage        = victron_dbus_get_int("Dc/0/Voltage", 100);

	/* Energy counters */
	info->energy.out_to_inverter  = victron_dbus_get_int("Energy/OutToInverter", 100);
	info->energy.solar_to_ac_in1  = victron_dbus_get_int("Energy/SolarToAcIn1", 100);
	info->energy.solar_to_ac_in2  = victron_dbus_get_int("Energy/SolarToAcIn2", 100);
	info->energy.solar_to_ac_out  = victron_dbus_get_int("Energy/SolarToAcOut", 100);
	info->energy.solar_to_battery = victron_dbus_get_int("Energy/SolarToBattery", 100);

	/* PV Trackers */
	info->pv_count = 0;
	for (i = 0; i < MAX_NR_PV_TRACKERS; i++) {
		char path[64];
		int enabled;

		snprintf(path, sizeof(path), "Pv/%d/Enabled", i);
		enabled = victron_dbus_get_int(path, 1);

		snprintf(path, sizeof(path), "Pv/%d/V", i);
		if (enabled == 0 && victron_dbus_get_int(path, 1) == 0 && i > 0)
			break;

		info->pv[i].enabled = enabled;

		snprintf(path, sizeof(path), "Pv/%d/MppOperationMode", i);
		info->pv[i].mpp_mode = victron_dbus_get_int(path, 1);

		snprintf(path, sizeof(path), "Pv/%d/Name", i);
		victron_dbus_get_str(path, info->pv[i].name, sizeof(info->pv[i].name));

		snprintf(path, sizeof(path), "Pv/%d/P", i);
		info->pv[i].power = victron_dbus_get_int(path, 100);

		snprintf(path, sizeof(path), "Pv/%d/V", i);
		info->pv[i].voltage = victron_dbus_get_int(path, 100);

		info->pv_count++;
	}

	/* System */
	info->system.soc          = victron_dbus_get_int("Soc", 1);
	info->system.state        = victron_dbus_get_int("State", 1);
	info->system.time_to_go   = victron_dbus_get_int("TimeToGo", 1);
	info->system.yield_power  = victron_dbus_get_int("Yield/Power", 100);
	info->system.yield_system = victron_dbus_get_int("Yield/System", 100);
	info->system.yield_user   = victron_dbus_get_int("Yield/User", 100);

	/* Cache the result */
	memcpy(&cached_info, info, sizeof(cached_info));
	last_update = now;
	initialized = 1;
}

#endif /* __linux__ */

/* vim: ts=4 sts=4 sw=4 nowrap
 */
