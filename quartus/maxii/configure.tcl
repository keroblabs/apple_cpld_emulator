# Configures a COPY of the tracked single-interface project inside one isolated
# remote build. The physical A18..A8 interface has no address-width variants.
package require ::quartus::project

if {[info exists quartus(args)]} {
    set args $quartus(args)
} else {
    set args $argv
}
if {[llength $args] != 1} {
    error "Expected PART"
}
set part [lindex $args 0]
if {$part ni {EPM240T100C5 EPM570T100C5 EPM570T144C5}} {
    error "Unsupported MAX II part: $part"
}

project_open cpld_top
set_global_assignment -name DEVICE $part
export_assignments
project_close
puts "Configured MAX II cpld_top for $part"
