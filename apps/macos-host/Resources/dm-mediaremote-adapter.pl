#!/usr/bin/perl
use strict;
use warnings;
use Cwd qw(abs_path);
use DynaLoader;

my $raw_dylib = shift @ARGV or die "usage: dm-mediaremote-adapter.pl /path/to/libDMMediaRemoteAdapter.dylib\n";
my $dylib = abs_path($raw_dylib) || $raw_dylib;
my $libref = DynaLoader::dl_load_file($dylib, 0x01)
  or die "dl_load_file failed: " . DynaLoader::dl_error() . "\n";
my $sym = DynaLoader::dl_find_symbol($libref, "dm_mr_perl_run")
  or die "dl_find_symbol failed: " . DynaLoader::dl_error() . "\n";
DynaLoader::dl_install_xsub("main::dm_mr_perl_run", $sym, $dylib);
dm_mr_perl_run();
