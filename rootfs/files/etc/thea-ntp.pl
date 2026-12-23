#!/usr/bin/perl
# Set the clock from an NTP server (SNTP, one packet each way). Uses only perl-base: the board has no NTP client.
# usage: thea-ntp.pl [server ...]
# The hardware clock is left alone: on the THEA1200 writing it fails and the RTC then stands still.
# Good to about a second, which is enough for file times, logs and certificates.
use strict;
use warnings;
use IO::Socket::INET;

my @servers = @ARGV ? @ARGV : ('pool.ntp.org', 'time.cloudflare.com', 'time.google.com');
my $EPOCH = 2208988800;    # seconds from 1900 (NTP) to 1970 (Unix)

sub query {
    my ($server) = @_;
    my $s = IO::Socket::INET->new(PeerAddr => $server, PeerPort => 123, Proto => 'udp') or return;
    # the server copies our transmit time back; a random value there ties the reply to this request
    my $nonce = pack('NN', int(rand(2**32)), int(rand(2**32)));
    my $request = pack('C', 0x23) . ("\0" x 39) . $nonce;    # version 4, client
    defined $s->send($request) or return;
    my $reply = '';
    my $ready = '';
    vec($ready, fileno($s), 1) = 1;
    select($ready, undef, undef, 3) > 0 or return;
    defined $s->recv($reply, 48) or return;
    return if length($reply) < 48;
    my ($flags, $stratum) = unpack('CC', $reply);
    return if ($flags & 7) != 4 || ($flags >> 6) == 3;    # not a server reply, or the server says it is not synchronised
    return if $stratum < 1 || $stratum > 15;
    return if substr($reply, 24, 8) ne $nonce;
    my ($seconds, $fraction) = unpack('NN', substr($reply, 40, 8));
    return if $seconds == 0;
    $seconds += 2**32 if $seconds < $EPOCH;    # NTP era 1 starts in 2036
    return int($seconds - $EPOCH + $fraction / 2**32 + 0.5);
}

for my $try (1 .. 5) {
    for my $server (@servers) {
        my $now = query($server);
        next unless defined $now;
        system('busybox', 'date', '-u', '-s', "\@$now") == 0 or die "thea-ntp: could not set the clock\n";
        print "thea-ntp: clock set from $server\n";
        exit 0;
    }
    sleep 2 * $try;
}
die "thea-ntp: no answer from any NTP server\n";
