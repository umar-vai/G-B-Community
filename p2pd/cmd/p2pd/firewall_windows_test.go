//go:build windows

package main

import "testing"

func TestPortCovered(t *testing.T) {
	cases := []struct {
		spec string
		port int
		want bool
	}{
		{"", 38492, true},
		{"*", 38492, true},
		{"38492", 38492, true},
		{"38491", 38492, false},
		{"80,38492", 38492, true},
		{"38000-39000", 38492, true},
		{"1-10,41642", 38492, false},
		{"junk", 38492, false},
	}
	for _, c := range cases {
		if got := portCovered(c.spec, c.port); got != c.want {
			t.Errorf("portCovered(%q, %d) = %v, want %v", c.spec, c.port, got, c.want)
		}
	}
}

func TestParseRule(t *testing.T) {
	f := parseRule(`v2.30|Action=Allow|Active=TRUE|Dir=In|Protocol=17|Profile=Private|Profile=Public|LPort=41642|App=C:\a b\p2pd.exe|Name=GB p2pd - internet (UDP)|`)
	if f["Action"] != "Allow" || f["Protocol"] != "17" || f["LPort"] != "41642" || f["App"] != `C:\a b\p2pd.exe` {
		t.Fatalf("bad parse: %v", f)
	}
	if f["Profile"] != "Private,Public" {
		t.Fatalf("profiles not joined: %q", f["Profile"])
	}
}
