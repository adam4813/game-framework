package main

import (
	"crypto/tls"
	"errors"
	"flag"
	"fmt"
	"log"
	"net/netip"
	"os"
	"os/signal"
	"strings"
	"syscall"
)

func main() {
	config, err := configure(os.Args[1:])
	if errors.Is(err, flag.ErrHelp) {
		return
	}
	if err != nil {
		log.Fatal(err)
	}
	relay, err := Start(config)
	if err != nil {
		log.Fatal(err)
	}
	secure := "off"
	if relay.TLS != nil {
		secure = relay.TLS.String()
	}
	log.Printf("Relay for %s: UDP %s, TCP %s, TLS %s", config.PublicIP, relay.UDP, relay.TCP, secure)

	stop := make(chan os.Signal, 1)
	signal.Notify(stop, os.Interrupt, syscall.SIGTERM)
	<-stop
	_ = relay.Close()
}

// configure reads the flags, each of which the environment can also set (-public-ip is RELAY_PUBLIC_IP). The secret
// has no flag: other users of a computer can read a command line.
func configure(args []string) (Config, error) {
	var config Config
	flags := flag.NewFlagSet("relay", flag.ContinueOnError)
	listen := flags.String("listen", "0.0.0.0", "IPv4 address to bind")
	public := flags.String("public-ip", "", "IPv4 address handed to clients (required)")
	flags.IntVar(&config.Port, "port", 3478, "UDP and TCP port")
	flags.IntVar(&config.TLSPort, "tls-port", 5349, "TLS port")
	certificate := flags.String("tls-cert", "", "certificate chain file (PEM); without it there is no TLS")
	key := flags.String("tls-key", "", "private key file (PEM)")
	minPort := flags.Uint("min-port", 49152, "first relay port; 0 with -max-port 0 lets the OS pick")
	maxPort := flags.Uint("max-port", 65534, "last relay port")
	flags.StringVar(&config.Realm, "realm", "game-framework", "TURN realm")
	secretFile := flags.String("secret-file", "", "file holding the shared secret, instead of RELAY_SECRET")
	flags.BoolVar(&config.AllowPrivate, "allow-private", false,
		"relay to loopback, private, link-local and multicast addresses (a LAN, or tests)")
	flags.IntVar(&config.Rate, "rate", 0, "testing: bytes per second per allocation and direction; 0 is no limit")
	flags.IntVar(&config.Queue, "queue", 65536, "testing: bytes that may wait at -rate before it drops")
	flags.Float64Var(&config.Loss, "loss", 0, "testing: fraction of datagrams lost")
	flags.Uint64Var(&config.Seed, "seed", 1, "testing: which datagrams -loss picks")

	var bad error
	flags.VisitAll(func(f *flag.Flag) {
		name := "RELAY_" + strings.ToUpper(strings.ReplaceAll(f.Name, "-", "_"))
		if value, ok := os.LookupEnv(name); ok && bad == nil {
			if err := flags.Set(f.Name, value); err != nil {
				bad = fmt.Errorf("%s: %w", name, err)
			}
		}
	})
	if bad != nil {
		return config, bad
	}
	if err := flags.Parse(args); err != nil {
		return config, err
	}

	var err error
	if config.Listen, err = netip.ParseAddr(*listen); err != nil {
		return config, fmt.Errorf("-listen: %w", err)
	}
	if config.PublicIP, err = netip.ParseAddr(*public); err != nil {
		return config, fmt.Errorf("-public-ip (or RELAY_PUBLIC_IP) is required: %w", err)
	}
	if *minPort > 65535 || *maxPort > 65535 {
		return config, errors.New("-min-port and -max-port must be ports")
	}
	config.MinPort, config.MaxPort = uint16(*minPort), uint16(*maxPort)

	config.Secret = os.Getenv("RELAY_SECRET")
	if *secretFile != "" {
		contents, err := os.ReadFile(*secretFile)
		if err != nil {
			return config, err
		}
		config.Secret = strings.TrimSpace(string(contents))
	}
	if config.Secret == "" {
		return config, errors.New("set the shared secret in RELAY_SECRET or -secret-file")
	}

	if *certificate != "" || *key != "" {
		pair, err := tls.LoadX509KeyPair(*certificate, *key)
		if err != nil {
			return config, fmt.Errorf("certificate: %w", err)
		}
		config.TLS = &tls.Config{Certificates: []tls.Certificate{pair}, MinVersion: tls.VersionTLS12}
	}
	return config, nil
}
