# Parse a bounded suffix of the local log. Emit only known tokens and validated
# decimal values, never names, arbitrary strings, raw lines or packets.
BEGIN {
    capacity = 32
    state = "unknown"
}

function uint(s) {
    return length(s) <= 13 && s ~ /^(0|[1-9][0-9]*)$/
}

function at(id, ms, restart) {
    if (restart || id != attempt) {
        attempt = id
        elapsed = tcp = toCar = toPhone = 0
        state = "unknown"
        phase = rtt = retrans = priority = ""
    }
    # The two forwarders can emit samples in slightly different order.
    if (ms + 0 > elapsed) elapsed = ms + 0
}

function push(step, ms, code) {
    events[count % capacity] = sprintf("{\"attempt\":%s,\"elapsed_ms\":%s,\"step\":\"%s\",\"code\":%s}", attempt, ms, step, code)
    count++
}

function observe(step, code) {
    if (step == "stopped" || step == "usb_disconnected") {
        state = "disconnected"
        phase = "stopped"
        toCar = toPhone = 0
    } else if (step ~ /^(usb_start_timeout|usb_config_timeout)$/) {
        state = "error"
        phase = "usb"
        last_error = step
    } else if (step ~ /^wifi_(timeout|rejected|malformed|truncated|io_error)$/) {
        last_error = step
        if (!tcp && state != "active") {
            state = "error"
            phase = "wifi"
        }
    } else if (step == "begin") {
        state = "connecting"
        phase = code == 2 ? "usb" : "phone"
    } else if (step == "bluetooth" && !tcp) {
        state = "connecting"
        phase = "phone"
    } else if (step ~ /^wifi_/ && !tcp) {
        state = "connecting"
        phase = "wifi"
    } else if (step ~ /^(usb_start|usb_configured|usb_retry|tcp_accepted|accessory_open)$/) {
        if (state == "active") return
        if (step == "tcp_accepted") tcp = 1
        state = "connecting"
        phase = (step == "usb_configured" && !tcp) ? "phone" : "usb"
    } else if (step == "first_tcp_to_usb" || step == "first_usb_to_tcp") {
        tcp = 1
        if (step == "first_tcp_to_usb") toCar = 1
        if (step == "first_usb_to_tcp") toPhone = 1
        state = toCar && toPhone ? "active" : "connecting"
        phase = toCar && toPhone ? "active" : "usb"
    }
}

length($0) > 512 || !sub(/^(.*[ \t])?aawgd(\[[0-9]+\])?: /, "") { next }

$1 == "Connection" && (NF == 5 || (NF == 6 && $6 ~ /^boot_ms=[0-9]+$/)) {
    if (!sub(/^attempt=/, "", $2) || !uint($2) ||
        !sub(/^elapsed_ms=/, "", $3) || !uint($3) ||
        !sub(/^step=/, "", $4) || !sub(/^code=/, "", $5) ||
        length($5) > 11 || $5 !~ /^-?(0|[1-9][0-9]*)$/) next
    if ($4 !~ /^(begin|bluetooth|tcp_accepted|accessory_open|first_tcp_to_usb|first_usb_to_tcp|stopped)$/ &&
        $4 !~ /^wifi_(info_sent|start_ok|connected|rejected|unknown|malformed|timeout|truncated|io_error|closed_after_tcp)$/ &&
        $4 !~ /^usb_(start|configured|start_timeout|config_timeout|disconnected|retry)$/) next
    at($2, $3, $4 == "begin")
    observe($4, $5)
    push($4, $3, $5)
    next
}

$1 == "Proxy" {
    if (!sub(/^attempt=/, "", $(NF-1)) || !uint($(NF-1)) ||
        !sub(/^elapsed_ms=/, "", $NF) || !uint($NF)) next
    if ($2 == "TCP:" && NF == 7 &&
        sub(/^rtt_us=/, "", $3) && uint($3) &&
        sub(/^pi_retrans_total=/, "", $5) && uint($5)) {
        at($6, $7, 0)
        rtt = $3
        retrans = $5
    } else if ($2 == "priority:" && NF == 9 &&
               sub(/^socket=/, "", $4) && uint($4)) {
        at($8, $9, 0)
        priority = $4
    } else if ($2 == "stats" && (NF == 14 || NF == 15) && $3 ~ /^(TCP->USB|USB->TCP):?$/ &&
               sub(/^write_bytes=/, "", $(NF-4)) && uint($(NF-4)) && $(NF-4) + 0 > 0) {
        # The beginning of the attempt may have rotated out. Infer traffic
        # only from completed writes and never manufacture first-byte events.
        at($(NF-1), $NF, 0)
        if (state != "disconnected")
            observe($3 ~ /^TCP/ ? "first_tcp_to_usb" : "first_usb_to_tcp", 0)
    } else if ($2 == "stall" && NF == 7 && $3 ~ /^(TCP->USB|USB->TCP)$/ &&
               $4 ~ /^operation=(write|partial_frame)$/ &&
               sub(/^age_ms=/, "", $5) && uint($5)) {
        at($6, $7, 0)
        warning = $3 == "TCP->USB" ? "usb_write_stall" : "tcp_write_stall"
        push($4 == "operation=write" ? warning : "partial_frame", $7, $5)
    }
}

END {
    printf "{\"api_version\":1,\"capabilities\":[\"report\"],\"status\":{\"state\":\"%s\"", state
    if (phase != "") printf ",\"phase\":\"%s\"", phase
    if (attempt != "") printf ",\"attempt\":%s,\"elapsed_ms\":%.0f", attempt, elapsed
    if (last_error != "") printf ",\"last_error\":\"%s\"", last_error
    printf "},\"events\":["
    oldest = count > capacity ? count - capacity : 0
    for (i = oldest; i < count; ++i) {
        if (i > oldest) printf ","
        printf "%s", events[i % capacity]
    }
    printf "]"
    if (priority != "" || rtt != "") {
        printf ",\"metrics\":{"
        if (priority != "") printf "\"socket_priority\":%s", priority
        if (priority != "" && rtt != "") printf ","
        if (rtt != "") printf "\"rtt_us\":%s,\"retransmissions\":%s", rtt, retrans
        printf "}"
    }
    print "}"
}
