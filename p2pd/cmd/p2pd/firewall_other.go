//go:build !windows

package main

import "errors"

func firewall(args []string) error {
	return errors.New("p2pd firewall is only needed on Windows")
}
