# Applies the SMP/DTS edits to the kernel work tree (/pmb/ksrc/tree); run inside nura.sh.
import sys
T = "/pmb/ksrc/tree/"
def edit(p, a, b):
    s = open(T + p).read()
    assert s.count(a) == 1, (p, a)
    open(T + p, "w").write(s.replace(a, b))

def smp():
    edit("arch/arm64/kernel/cpu_ops.c", "extern const struct cpu_operations smp_spin_table_ops;\n",
         "extern const struct cpu_operations smp_spin_table_ops;\n#ifdef CONFIG_ARCH_MEDIATEK\n"
         "extern const struct cpu_operations mt6735_smp_ops;\n#endif\n")
    edit("arch/arm64/kernel/cpu_ops.c", "\t&smp_spin_table_ops,\n\t&cpu_psci_ops,\n",
         "\t&smp_spin_table_ops,\n\t&cpu_psci_ops,\n#ifdef CONFIG_ARCH_MEDIATEK\n\t&mt6735_smp_ops,\n#endif\n")
    with open(T + "arch/arm64/kernel/Makefile", "a") as f:
        f.write("\n# MT6735/MT6753 secondary CPU power-up through the SPM\n"
                "obj-$(CONFIG_ARCH_MEDIATEK)\t\t+= smp_mt6735.o\n")

def dts():
    p = "arch/arm64/boot/dts/mediatek/mt6753-vnpt-lotuss3.dts"
    edit(p, """/* Only the boot CPU for bring-up; secondary cores need firmware/SMP work */
/delete-node/ &cpu1;
/delete-node/ &cpu2;
/delete-node/ &cpu3;
""", """/*
 * MT6753: 8 Cortex-A53 in two clusters. The stock firmware's PSCI CPU_ON does not power the core,
 * so every CPU uses the "mediatek,mt6735-smp" method (arch/arm64/kernel/smp_mt6735.c).
 */
&cpu0 { enable-method = "mediatek,mt6735-smp"; };
&cpu1 { enable-method = "mediatek,mt6735-smp"; };
&cpu2 { enable-method = "mediatek,mt6735-smp"; };
&cpu3 { enable-method = "mediatek,mt6735-smp"; };

/ {
	cpus {
		cpu4: cpu@100 {
			device_type = "cpu";
			compatible = "arm,cortex-a53";
			reg = <0x100>;
			enable-method = "mediatek,mt6735-smp";
		};

		cpu5: cpu@101 {
			device_type = "cpu";
			compatible = "arm,cortex-a53";
			reg = <0x101>;
			enable-method = "mediatek,mt6735-smp";
		};

		cpu6: cpu@102 {
			device_type = "cpu";
			compatible = "arm,cortex-a53";
			reg = <0x102>;
			enable-method = "mediatek,mt6735-smp";
		};

		cpu7: cpu@103 {
			device_type = "cpu";
			compatible = "arm,cortex-a53";
			reg = <0x103>;
			enable-method = "mediatek,mt6735-smp";
		};

		cpu-map {
			cluster0 {
				core0 { cpu = <&cpu0>; };
				core1 { cpu = <&cpu1>; };
				core2 { cpu = <&cpu2>; };
				core3 { cpu = <&cpu3>; };
			};

			cluster1 {
				core0 { cpu = <&cpu4>; };
				core1 { cpu = <&cpu5>; };
				core2 { cpu = <&cpu6>; };
				core3 { cpu = <&cpu7>; };
			};
		};
	};
};
""")
    # charger: measure only until the charging question is settled
    edit(p, "\t\tcompatible = \"mediatek,mt6328-charger\";\n\t\tmediatek,allow-charging;\n",
         "\t\tcompatible = \"mediatek,mt6328-charger\";\n")

{"smp": smp, "dts": dts}[sys.argv[1]]()
